"""The save manager's writes: snapshots, labels, restore, import and export. Every one of them:

1. takes the profile lock (saves.lock) and holds it to the end, so the game cannot start meanwhile and a running game
   makes the write refuse (Busy): restore and import only ever run with the game closed;
2. finishes any swap an earlier companion was killed in (recover);
3. backs up first: restore makes a pre-restore snapshot, import a pre-import snapshot. If that backup fails nothing
   else happens;
4. stages the new save privately (<profile>/save/.companion-new-<uid>), then swaps it in with two renames
   (save/<uid> -> .companion-old-<uid>, staging -> save/<uid>) and deletes the old copy. A crash leaves either the old
   save in place or the staged one ready; recover() completes or rolls back the swap at the next write.

Snapshots go into the game's backup store (runtime/save_backup.h) under the names and manifest it
reads: <UTC time>[-NNN]-<reason>/ with manifest.json (format 1, reason, created_utc, user, game_version, hash, files,
size), published by one rename after the manifest is written. Reasons manual, pre-restore and pre-import are
protected: the game never prunes them. A player's name for a snapshot is label.txt beside the manifest (the game's hash
leaves both out). Only save data moves: the profile lock, settings, the backup history and other users stay as they
are.

Import sources are found by their content, not by a tool's name: the folder (or the folder inside a .zip) that holds
slot_NN/progress.sav. That covers Ryujinx (bis/user/save/<index>/0), yuzu and Eden (nand/user/save/0000000000000000/
<user>/0100F2C0115B6000), JKSV (a folder or .zip per backup) and Checkpoint (saves/0x0100F2C0115B6000 .../<date>).
Tool files beside the save (ExtraData*, .nx_save_meta.bin) are left out. A save whose layout is unknown, or newer than
the install's game version, is refused.
"""
import datetime
import json
import os
import shutil
import tempfile
import zipfile
from pathlib import Path, PurePosixPath

from . import paths, profiles, saves

STAGE = '.companion-new-'
OLD = '.companion-old-'
TOOL_FILES = {'.nx_save_meta.bin', 'ExtraData0', 'ExtraData1', 'manifest.json', 'label.txt'}
PROTECTED = ('manual', 'pre-edit', 'pre-import', 'pre-restore', 'pre-update')
LAYOUT_ORDER = {'1.2.1': 121, '1.4.x': 143}


class Refused(Exception):
    """A write the companion will not do; the message says why, for the page."""


def _now():
    t = datetime.datetime.now(datetime.timezone.utc)
    return t, t.strftime('%Y%m%d-%H%M%S-') + f'{t.microsecond // 1000:03d}', \
        t.strftime('%Y-%m-%dT%H:%M:%S.') + f'{t.microsecond // 1000:03d}Z'


def _next_name(store, reason):
    """<UTC>[-NNN]-<reason>, sorting after every snapshot in the store (runtime/save_backup.c new_backup)."""
    _, base, created = _now()
    names = sorted((e['name'] for e in _listing(store)), key=lambda n: (n[:19], _seq(n)))
    seq = 0
    if names and base <= names[-1][:19]:
        base, seq = names[-1][:19], _seq(names[-1]) + 1
    while True:
        name = f'{base}-{seq:03d}-{reason}' if seq else f'{base}-{reason}'
        if not (store / name).exists():
            return name, created
        seq += 1


def _seq(name):
    rest = name[20:].split('-', 1)[0] if len(name) > 20 else ''
    return int(rest) if rest.isdigit() else 0


def _listing(store):
    out = []
    try:
        for d in store.iterdir():
            if d.is_dir() and saves.parse_backup_name(d.name):
                out.append({'name': d.name})
    except OSError:
        pass
    return out


def _layout_of(root):
    for p in sorted(Path(root).glob('slot_*/progress.sav')):
        try:
            return saves.read_progress(p).layout
        except (OSError, ValueError):
            return None
    return None


def _copy_save(src, dest):
    """Copy a save tree, leaving out the store's and the tools' own files at its top."""
    src, dest = Path(src), Path(dest)
    dest.mkdir(parents=True)
    for e in src.iterdir():
        if e.name in TOOL_FILES:
            continue
        if e.is_dir():
            shutil.copytree(e, dest / e.name)
        else:
            shutil.copy2(e, dest / e.name)
    for root, dirs, files in os.walk(dest):
        for f in files:
            os.chmod(Path(root) / f, 0o644)


def recover(profile):
    """Finish or roll back a swap a killed companion left (lock held by the caller)."""
    save = Path(profile) / 'save'
    if not save.is_dir():
        return
    for old in save.glob(OLD + '*'):
        uid = old.name[len(OLD):]
        live, stage = save / uid, save / (STAGE + uid)
        if not live.exists():
            os.rename(stage if stage.is_dir() else old, live)   # forward if the staged copy is whole, else back
        if old.exists():
            shutil.rmtree(old)
    for stage in save.glob(STAGE + '*'):
        shutil.rmtree(stage)   # staged but never swapped in: the swap had not started


def _swap_in(profile, user, staged):
    save = Path(profile) / 'save'
    live, old = save / user, save / (OLD + user)
    if live.exists():
        os.rename(live, old)
    os.rename(staged, live)
    if old.exists():
        shutil.rmtree(old)


def _snapshot_locked(profile, user, reason, label=''):
    src = saves.save_dir(profile, user)
    if not src.is_dir():
        raise Refused('there is no save to back up')
    store = Path(profile) / 'save-backup'
    store.mkdir(exist_ok=True)
    staging = Path(tempfile.mkdtemp(prefix='.companion-', dir=store))
    try:
        shutil.rmtree(staging)
        _copy_save(src, staging)
        digest, files, size = saves.tree_hash(staging)
        if reason == 'pre-edit' and (digest, files, size) != saves.tree_hash(src):
            raise Refused('The backup differs from the original. No edit was made.')
        name, created = _next_name(store, reason)
        layout = _layout_of(staging)
        manifest = {'format': 1, 'reason': reason, 'created_utc': created, 'user': user,
                    'game_version': {'1.2.1': '1.2.1', '1.4.x': '1.4.3'}.get(layout, 'unknown'),
                    'hash': digest, 'files': files, 'size': size}
        (staging / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n', encoding='utf-8')
        if label:
            (staging / 'label.txt').write_text(label.strip()[:80] + '\n', encoding='utf-8')
        os.rename(staging, store / name)   # published whole, with its manifest
        return name
    finally:
        if staging.exists():
            shutil.rmtree(staging, ignore_errors=True)


def _locked(profile):
    try:
        return saves.lock(profile)
    except saves.Busy:
        raise Refused('The game is running (or another companion is writing). Close the game first.') from None
    except OSError as e:
        raise Refused(f'The profile cannot be locked ({e}); nothing was changed.') from None


def snapshot(profile, user, label=''):
    with _locked(profile):
        recover(profile)
        return _snapshot_locked(profile, user, 'manual', label)


def set_label(profile, name, label):
    d = Path(profile) / 'save-backup' / name
    if not saves.parse_backup_name(name) or not d.is_dir():
        raise Refused('no such snapshot')
    with _locked(profile):
        if label.strip():
            (d / 'label.txt').write_text(label.strip()[:80] + '\n', encoding='utf-8')
        elif (d / 'label.txt').exists():
            (d / 'label.txt').unlink()


def delete(profile, name):
    """Delete one of the player's snapshots (manual and pre-* ones); the game's own rotate by themselves."""
    parsed = saves.parse_backup_name(name)
    d = Path(profile) / 'save-backup' / name
    if not parsed or not d.is_dir():
        raise Refused('no such snapshot')
    if parsed[0] not in PROTECTED:
        raise Refused('the game keeps and removes its own backups by itself')
    with _locked(profile):
        shutil.rmtree(d)


def check_backup(d):
    """The backup's manifest hash against its files; Refused when they differ (a damaged copy)."""
    m = paths.read_json(Path(d) / 'manifest.json') or {}
    if m.get('hash'):
        if saves.tree_hash(d)[0] != m['hash']:
            raise Refused('this backup does not match its manifest (damaged); it was not restored')
    if not list(Path(d).glob('slot_*/progress.sav')):
        raise Refused('this backup holds no save slots')


def restore(profile, user, name):
    d = Path(profile) / 'save-backup' / name
    if not saves.parse_backup_name(name) or not d.is_dir():
        raise Refused('no such backup')
    m = paths.read_json(d / 'manifest.json') or {}
    if m.get('user') and m['user'] != user:
        raise Refused('this backup belongs to another user')
    with _locked(profile):
        recover(profile)
        check_backup(d)
        before = None
        if saves.save_dir(profile, user).is_dir():
            before = _snapshot_locked(profile, user, 'pre-restore')
        stage = Path(profile) / 'save' / (STAGE + user)
        _copy_save(d, stage)
        _swap_in(profile, user, stage)
        return before


# ---- import and export

def _roots_in(base):
    """Folders under base (depth <= 7) that hold slot_NN/progress.sav."""
    found = []
    base = Path(base)
    for dirpath, dirnames, filenames in os.walk(base):
        depth = len(Path(dirpath).relative_to(base).parts)
        if depth > 7:
            dirnames[:] = []
            continue
        if any(d.startswith('slot_') and (Path(dirpath) / d / 'progress.sav').is_file() for d in dirnames):
            found.append(Path(dirpath))
            dirnames[:] = []
    return found


def _safe_extract(zpath, dest):
    with zipfile.ZipFile(zpath) as z:
        total = 0
        for info in z.infolist():
            p = PurePosixPath(info.filename.replace('\\', '/'))
            if p.is_absolute() or '..' in p.parts or (p.parts and ':' in p.parts[0]):
                raise Refused(f'unsafe path in the archive: {info.filename}')
            total += info.file_size
            if total > 2 << 30:
                raise Refused('the archive unpacks to more than 2 GB; not a save')
        z.extractall(dest)


class Source:
    """An import source opened for preview: the save root inside it (a temporary copy for a .zip)."""
    def __init__(self, path, work):
        path = Path(path)
        self.tmp = None
        if path.is_file() and zipfile.is_zipfile(path):
            self.tmp = Path(tempfile.mkdtemp(dir=work))
            _safe_extract(path, self.tmp)
            base = self.tmp
        elif path.is_dir():
            base = path
        else:
            raise Refused('pick a save folder or a .zip of one')
        roots = _roots_in(base)
        if not roots:
            self.close()
            raise Refused('no TotK save in it (no slot_NN/progress.sav)')
        if len(roots) > 1:
            self.close()
            raise Refused('more than one save in it; pick the folder of the one you want: ' +
                          ', '.join(str(r.relative_to(base)) for r in roots[:4]))
        self.root = roots[0]
        self.slots = saves.save_summary(self.root)
        self.layout = _layout_of(self.root)

    def close(self):
        if self.tmp:
            shutil.rmtree(self.tmp, ignore_errors=True)
            self.tmp = None


def install_game_version(install):
    st = paths.read_json(Path(install) / 'totk-install.json') if install else None
    return (st or {}).get('version')


def import_problem(src, install):
    if not src.layout:
        return 'this save has a layout the companion does not know; it was not imported'
    game = install_game_version(install)
    if game:
        want = 143 if game.startswith('1.4') else 121
        if LAYOUT_ORDER[src.layout] > want:
            return f'this save is from game {src.layout}, newer than this install\'s game {game}; it would not load'
    return None


def import_save(profile, user, path, install, work):
    src = Source(path, work)
    try:
        problem = import_problem(src, install)
        if problem:
            raise Refused(problem)
        with _locked(profile):
            recover(profile)
            before = None
            if saves.save_dir(profile, user).is_dir():
                before = _snapshot_locked(profile, user, 'pre-import')
            (Path(profile) / 'save').mkdir(exist_ok=True)
            stage = Path(profile) / 'save' / (STAGE + user)
            _copy_save(src.root, stage)
            _swap_in(profile, user, stage)
            return before
    finally:
        src.close()


def export_zip(profile, user, dest_folder, work):
    """A .zip of the committed save with the save's files at its top (the layout JKSV and Checkpoint restore from)."""
    tmp = Path(tempfile.mkdtemp(dir=work))
    try:
        copy = saves.snapshot(profile, user, tmp / 'save')
        _, stamp, _ = _now()
        out = Path(dest_folder) / f'TotK-save-{stamp[:15]}.zip'
        n = 1
        while out.exists():
            out = Path(dest_folder) / f'TotK-save-{stamp[:15]}-{n}.zip'
            n += 1
        part = out.with_suffix('.zip.tmp')
        with zipfile.ZipFile(part, 'w', zipfile.ZIP_DEFLATED) as z:
            for p in sorted(copy.rglob('*')):
                if p.is_file():
                    z.write(p, p.relative_to(copy).as_posix())
        os.replace(part, out)
        return out
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
