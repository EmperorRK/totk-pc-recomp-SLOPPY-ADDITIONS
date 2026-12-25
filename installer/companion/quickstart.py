"""Start a profile without the window: python -m installer.companion --play [profile], and a desktop shortcut that does
it. Steam, Playnite and other launchers take the same command or the shortcut.

A start that is refused (the game runs already, the setup is building, the profile is gone) opens the window instead: the
reason waits in the state folder for the Play page, which a companion that already runs shows as well.
"""
import os
import re
import subprocess
from pathlib import Path

from .. import shortcuts
from . import mods, play
from .manager import Refused

PROBLEM = 'start-problem.txt'


def run(install, wanted, state):
    """Play the profile with this id or name ('' is the one in use). The game's process, None when it was
    refused."""
    try:
        if not install:
            raise Refused('No game install was found.')
        entries = play.load(install)
        if wanted:
            entry = next((e for e in entries if e['id'] == wanted), None) \
                or next((e for e in entries if e['name'].casefold() == wanted.casefold()), None)
            if not entry:
                raise Refused('The profile this shortcut starts is gone. Choose another one.')
            if entry is not play.current(install, entries):
                play.select(install, entry['id'])
        return play.start(install)
    except (Refused, mods.Refused, OSError) as e:
        (Path(state) / PROBLEM).write_text(str(e), encoding='utf-8')
        return None


def problem(state):
    """The reason of the last refused start, once."""
    f = Path(state) / PROBLEM
    try:
        text = f.read_text(encoding='utf-8')
        f.unlink()
        return text
    except OSError:
        return None


def shortcut(install, pid):
    """Put a shortcut to one profile on the desktop. Its file name."""
    install = Path(install).absolute()
    entry = play._find(play.load(install), pid)
    command = shortcuts.companion_command(install)
    if not command:
        raise Refused('Shortcuts need the game installed by the setup.')
    program, args = command[0], [*command[1], '--play', entry['id']]   # by id: a renamed profile keeps its shortcut
    label = 'TotK - ' + (re.sub(r'[<>:"/\\|?*\x00-\x1f]', ' ', entry['name']).strip(' .') or 'Profile')
    try:
        if os.name == 'nt':
            path = shortcuts._folder(16) / f'{label}.lnk'   # CSIDL_DESKTOPDIRECTORY
            shortcuts._save(path, program, subprocess.list2cmdline(args), play.exe_of(install))
        else:
            path = shortcuts._desktop_dir() / f'{label}.desktop'
            icon = install / 'totk.png'
            entry = shortcuts.desktop_entry(label, [program, *args], icon if icon.is_file() else 'applications-games')
            shortcuts._publish(path, entry, 0o755)
    except (OSError, subprocess.TimeoutExpired) as e:
        raise Refused(f'The shortcut was not made: {e}') from None
    return path.name

