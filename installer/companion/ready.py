"""What the Play page says before the game starts: whether the start rebuilds the game for the mods, how old the last
save backup is, and whether a newer release waits.

rebuild_due() answers as the game does at its start (runtime/cheats.c rebuild_if_needed): a mod's ExeFS patch, plugin or
code cheat the build does not have, a merge that is not made yet, or a built plugin whose mod is gone. It only reads.
The rebuild and the update are the setup's own (build-cache/rebuild.txt, installer/selfupdate.py), started from here.
"""
import os
import subprocess
import sys
from pathlib import Path

from .. import layout as layouts
from .. import merge, romfslite, selfupdate, updatecheck
from . import mods
from .manager import Refused

BOOT = "import os, runpy, sys; sys.path.insert(0, os.path.abspath(sys.argv.pop(1))); " \
       "runpy.run_module('installer.selfupdate', run_name='__main__', alter_sys=True)"   # runtime/update.c BOOT
_hashes = {}   # (path, size, time) -> FNV-1a of a mod's code file: a plugin has megabytes


def _tools():
    folder = str(Path(__file__).resolve().parents[2] / 'tools')
    if folder not in sys.path:
        sys.path.insert(0, folder)
    import cheats
    import exefs_patches
    import exefs_plugins
    return cheats, exefs_patches, exefs_plugins


def _status(install, name):
    """{(key, content hash): kind} of a build-cache status file (tools/exefs_patches.py)."""
    try:
        text = (Path(install) / 'build-cache' / name).read_text(encoding='utf-8', errors='replace')
    except OSError:
        return {}
    rows = (line.split('\t') for line in text.splitlines())
    return {(r[0], r[1]): r[2] for r in rows if len(r) > 2}


def _content(fnv, path):
    st = path.stat()
    key = (str(path), st.st_size, st.st_mtime_ns)
    if key not in _hashes:
        _hashes[key] = fnv(path.read_bytes())
    return _hashes[key]


def _writes_code(cheats, words):
    """runtime/cheats.c classify: an instruction write into main (opcode 0, main's region) before anything the VM
    cannot run."""
    try:
        ops = cheats.ops(words)
    except ValueError:
        return False
    for op in ops:
        if op[0] == 0 and (op[1][0] >> 20) & 0xF == 0:
            return True
        if cheats.vm_ok(op):
            return False
    return False


def code_due(install):
    """The enabled mods with code the build does not have, and whether a built plugin's mod is gone."""
    folder = mods.mods_dir(install)
    names = set(mods._entries(folder))
    on = names - mods.order_and_disabled(install)[1]
    cheats, patches, plugins = _tools()
    due = set()
    built, stale = _status(install, 'exefs.status'), _status(install, 'plugins.stale')
    for mod, rel, f in patches.patch_files(folder):
        if mod in on and (cheats.fnv(f'{mod}/{rel}'.encode()), _content(cheats.fnv, f)) not in built:
            due.add(mod)
    built, seen = _status(install, 'plugins.status'), set()
    for mod, rel, f in plugins.plugin_files(folder):
        key = cheats.fnv(f'{mod}/{rel}'.encode())
        seen.add(key)
        if mod in on and mod not in due:
            line = (key, _content(cheats.fnv, f))
            if line not in built or line in stale:
                due.add(mod)
    gone = any(kind == 'plugin' and key not in seen for (key, _), kind in built.items())
    build, built = mods.main_build_id(install)[:16], _status(install, 'cheats.status')
    for mod, f in cheats.cheat_files(folder, build) if build else ():
        if mod not in on or mod in due:
            continue
        for c in cheats.parse(f.read_text(encoding='utf-8-sig', errors='replace'), mod):
            content = cheats.fnv(' '.join(f'{w:08X}' for w in c.words).encode())
            if (c.key, content) not in built and _writes_code(cheats, c.words):
                due.add(mod)
                break
    return sorted(due), gone


def merge_due(install):
    """Whether the game asks for a merge at its start (runtime/mods.c resolve_merged_archives). Looser than
    merge.merge_is_current, which decides whether the setup merges again once it runs."""
    install = Path(install)
    _, disabled, mode = merge.read_ini_mods(install)
    if romfslite.split_mods(install, disabled):
        return True
    if mode == 'off':
        return False
    archives, stamp = merge.discover_tkcl_mods(install), merge.read_stamp(install) or {}
    if stamp.get('format') != merge.STAMP_FORMAT:
        stamp = {}
    prepared = {}
    if stamp:
        for line in merge.stamp_path(install).read_text(encoding='utf-8', errors='replace').splitlines():
            if line.startswith('prepared=') and '\t' in line:
                name, pid = line[9:].split('\t', 1)
                prepared[name] = merge.prepared_dir(install, pid)
    ready = {m.name: prepared[m.name] for m in archives if (prepared.get(m.name, Path()) / 'romfs').is_dir()
             and m.name in prepared}
    folders = 'folder' in stamp
    if not folders:
        indexes = {n: merge.read_index(p / merge.INDEX_NAME) for n, p in ready.items() if (p / merge.INDEX_NAME).is_file()}
        if merge.folder_conflicts(install, indexes or None)[2]:
            return True
    if not archives and not folders:
        return False
    return not (stamp.get('runtime_key') == merge.runtime_key(install, archives, folders)
                and (merge.merged_root(install) / 'romfs').is_dir() and len(ready) == len(archives))


def rebuild_due(install):
    """None when the game starts at once, else what the setup does first. failed: a rebuild was asked for after the
    last one that finished, so the game may start without these mods' code instead of trying again. off: totk.ini has
    mods_rebuild = off, so only a rebuild asked for here happens."""
    install = Path(install)
    cache = install / 'build-cache'
    if not (cache / 'rebuild.txt').is_file():
        return None   # a build without the setup never rebuilds itself
    names, gone = code_due(install)
    merging = merge_due(install)
    if not (names or gone or merging):
        return None

    def when(name):
        try:
            return (cache / name).stat().st_mtime
        except OSError:
            return 0
    asked = when('rebuild.skip')
    done = max(when(n) for n in ('cheats.status', 'exefs.status', 'plugins.status', 'mods-merged/merge.stamp'))
    return {'mods': names, 'gone': gone, 'merge': merging, 'failed': asked > done,
            'off': mods._mods_keys(install).get('mods_rebuild') == 'off'}


def rebuild(install, popen=subprocess.Popen):
    """The setup's rebuild window, which closes when it is done instead of starting the game (installer/gui.py)."""
    install = Path(install)
    try:
        cmd = (install / 'build-cache' / 'rebuild.txt').read_text(encoding='utf-8').splitlines()
    except OSError:
        raise Refused('This install has no setup to rebuild with. Run the setup on this folder again.') from None
    cmd = [line for line in cmd if line]
    if not cmd:
        raise Refused('build-cache/rebuild.txt is empty. Run the setup on this folder again.')
    if not Path(cmd[0]).is_absolute():
        cmd[0] = str(install / cmd[0])
    return _spawn(cmd + ['--no-start'], install, popen, 'The rebuild')


def _spawn(cmd, cwd, popen, what):
    flags = subprocess.DETACHED_PROCESS if os.name == 'nt' else 0
    try:
        return popen(cmd, cwd=str(cwd), creationflags=flags, close_fds=True, stdin=subprocess.DEVNULL,
                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=os.name != 'nt')
    except OSError as e:
        raise Refused(f'{what} did not start: {e}') from None


# ---- updates (installer/selfupdate.py)

def _pythonw(python):
    window = python.with_name('pythonw.exe')
    return str(window if os.name == 'nt' and window.is_file() else python)


def update_view(install):
    """What the last check found. Nothing is asked here: only Check for updates, or the game's automatic updates, go
    online. Under RecompLauncher, in a source build and in the AppImage there is no update from here."""
    layout = layouts.find()
    if selfupdate.supported(layout):
        return {'state': 'unsupported'}
    st, local = selfupdate.read_status(install), selfupdate.local_release(layout.root)
    state, latest = str(st.get('state') or ''), str(st.get('latest') or '')
    if state != 'error' and state != 'checking' and not updatecheck.newer(local, latest):
        state = 'current' if state else ''
    out = {'state': state, 'local': updatecheck.display_version(local), 'latest': updatecheck.version_number(latest),
           'done': st.get('done'), 'size': st.get('size'), 'error': str(st.get('error') or ''),
           'full_only': bool(st.get('full_only')), 'url': updatecheck.RELEASES_URL}
    if state in ('available', 'downloading', 'staging', 'ready'):
        try:
            out['notes'] = (selfupdate.folder(install) / selfupdate.NOTES).read_text(encoding='utf-8')
        except OSError:
            pass
    return out


def update_run(install, command, popen=subprocess.Popen):
    """check, prepare (the download) or apply (once this companion has closed: the update replaces the folder its
    Python runs from, so apply runs from the downloaded setup and waits for this process)."""
    layout = layouts.find()
    why = selfupdate.supported(layout)
    if why:
        raise Refused(f'No update from here: {why}.')
    if command != 'apply':
        return _spawn([_pythonw(Path(sys.executable)), '-c', BOOT, str(layout.root), command, '--dest', str(install)],
                      install, popen, 'The update')
    stage = selfupdate.folder(install) / selfupdate.STAGE
    if not selfupdate.staged_version(install):
        raise Refused('The downloaded update is gone. Check for updates again.')
    return _spawn([_pythonw(layouts.release_python(stage)), '-c', BOOT, str(stage), 'apply', '--dest', str(install),
                   '--pid', str(os.getpid())], install, popen, 'The update')
