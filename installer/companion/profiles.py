"""Which save profile the companion uses.

The game's profile folder (runtime/cmdline.c cmdline_folders): TOTK_PROFILE_DIR when set (relative to the install folder),
else totk.ini's profile_dir, which the Play page writes (play.py), else <install>/profile. Under RecompLauncher (RECOMPLAUNCHER=1) the install is <release>/game, so the same rule gives
<release>/game/profile (recomplauncher.json "saves"); a launcher that moves saves elsewhere later is found through its
TOTK_PROFILE_DIR in the same way.

Order: --profile; the install the companion was started for (F1, the shortcut, --install); a profile the player chose
here before (profile.json, written only by an explicit choice); the last install the setup made (installer/recent.py).
When there is no install context and more than one candidate holds saves, the companion does not guess: the Saves page
lists them and the player picks one (PLAN-companion section 7 item 3, safe default). Nothing is scanned beyond these.
"""
import os
import re
from dataclasses import dataclass
from pathlib import Path

from . import paths

CHOICE = 'profile.json'


@dataclass
class Candidate:
    path: Path
    source: str          # 'argument', 'install', 'chosen', 'recent'
    users: list          # save/<uid> folder names with at least one slot

    def as_json(self):
        return {'path': str(self.path), 'source': self.source, 'users': self.users, 'populated': bool(self.users)}


def ini_profile_dir(install):
    """totk.ini's profile_dir as runtime/cfg.c reads it: any section, the last line that has a value, quotes off."""
    try:
        text = (Path(install) / 'totk.ini').read_text(encoding='utf-8-sig', errors='replace')
    except OSError:
        return None
    value = None
    for line in text.splitlines():
        m = re.match(r'\s*(?:totk_)?profile_dir\s*=\s*(.*?)\s*$', line, re.IGNORECASE)
        if m:
            v = m.group(1)
            if len(v) >= 2 and v[0] == v[-1] == '"':
                v = v[1:-1]
            value = v or value
    return value


def profile_of(install, environ=os.environ):
    install = Path(install)
    v = environ.get('TOTK_PROFILE_DIR') or ini_profile_dir(install)
    if v:
        p = Path(v)
        return p if p.is_absolute() else install / p
    return install / 'profile'


def users_in(profile):
    save = Path(profile) / 'save'
    try:
        return sorted(d.name for d in save.iterdir()
                      if d.is_dir() and len(d.name) == 32 and any(d.glob('slot_*/progress.sav')))
    except OSError:
        return []


def active_user(profile):
    """The user the game plays as (<profile>/account.uid, runtime/ov_system.c load_uid): 16 bytes, lo then hi, little
    endian; the save folder is hi then lo in hex. None when the file is missing or short."""
    try:
        raw = (Path(profile) / 'account.uid').read_bytes()
    except OSError:
        return None
    if len(raw) < 16:
        return None
    lo, hi = int.from_bytes(raw[:8], 'little'), int.from_bytes(raw[8:16], 'little')
    return f'{hi:016x}{lo:016x}'


def candidates(state, install=None, profile=None):
    out, seen = [], set()

    def add(p, source):
        if not p:
            return
        p = Path(p)
        key = os.path.normcase(str(p.resolve()))
        if key in seen:
            return
        seen.add(key)
        out.append(Candidate(p, source, users_in(p)))

    add(profile, 'argument')
    if install:
        add(profile_of(install), 'install')
    chosen = (paths.read_json(Path(state) / CHOICE) or {}).get('profile')
    if isinstance(chosen, str) and Path(chosen).is_dir():
        add(chosen, 'chosen')
    try:
        from .. import recent
        dest = recent.load().get('dest')
    except Exception:
        dest = None
    if dest:
        add(profile_of(dest), 'recent')
    return out


def pick(cands):
    """(the candidate to use or None, whether the player must choose). An argument, an install or an earlier choice
    wins outright; otherwise the only populated candidate; with two or more populated ones, nobody is picked."""
    for c in cands:
        if c.source in ('argument', 'install', 'chosen'):
            return c, False
    populated = [c for c in cands if c.users]
    if len(populated) == 1:
        return populated[0], False
    if not populated and cands:
        return cands[0], False
    return None, len(populated) > 1


def choose(state, profile):
    paths.write_json(Path(state) / CHOICE, {'profile': str(Path(profile))})
