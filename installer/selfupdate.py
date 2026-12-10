"""In-game updates: the settings menu's Updates rows (runtime/update.c) run this with the build kit's Python.

    check   --dest DIR             ask GitHub for the latest release (updatecheck.py) and write the answer
    prepare --dest DIR             check, and when a newer release has the small update download, download it, check
                                   it and stage it
    apply   --dest DIR --pid N     wait until the game (process N) has exited, then start the staged setup's window in
                                   its rebuild mode on DIR: it installs the release and starts the game again

This is the quick update of the README ("Updating") done for the player. The small update download is unpacked over a
setup folder of the release before it, and the install's build kit (<install>/build-kit, installer/layout.py) is one:
the staged setup is a copy of the kit, its files hard-linked so it costs no space, with the download unpacked over it.
Every file the download replaces is unlinked first, so the kit's own copy is never written through the link. The
staged setup then runs as any setup folder does: its update-manifest.json makes the check step refuse it when the
kit's toolchain is not the one the release was built with (steps.py update_base_problem), and its kit step copies it
into build-kit. The kit cannot run the update itself, as the kit step replaces the folder its Python runs from.

Everything lives in <install>/build-cache/update/:

    status.json     what the menu shows, replaced atomically on every change:
                    {"format": 1, "state": "...", "local": "1.3.5.2", "latest": "1.3.6", "url": "<release page>",
                     "done": bytes, "size": bytes, "full_only": 0|1, "error": "...", "time": unix seconds}
                    state: checking, current, available, downloading, staging, ready, installing (apply started
                    the setup window), error, unsupported.
                    full_only 1: the release has no small download, or this kit cannot take it: the release page
                    has the full setup.
    setup/          the staged setup folder (a release folder, layout.is_release) while state is ready
    lock            held while a command runs, so the menu's button and the start's automatic check never overlap
    *.zip.part      a download in progress

A newer release is one whose number is higher than the kit's VERSION (updatecheck.newer). The download is checked
against the size and the SHA-256 GitHub lists for it (the asset's digest) before anything is unpacked, and its member
names may not leave the staged folder. Standard library only: the release's Python carries no HTTP library beyond
urllib.
"""
import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import time
import urllib.request
import zipfile
from pathlib import Path, PurePosixPath

from . import layout as layouts
from . import updatecheck

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / 'tools'))
import release_manifest as manifest_reader  # noqa: E402

FORMAT = 1
FOLDER = Path('build-cache', 'update')
STATUS = 'status.json'
STAGE = 'setup'
ASSET = re.compile(r'-update-windows\.zip$', re.IGNORECASE)
UPDATE_MANIFEST = 'update-manifest.json'
MAX_DOWNLOAD = 1 << 30           # the small download is tens of MB; anything this large is not it
DOWNLOAD_TIMEOUT = 30.0
CHUNK = 1 << 20
PROGRESS_SECONDS = 0.5
WAIT_SECONDS = 120.0             # how long apply waits for the game to exit


class UpdateError(Exception):
    pass


def folder(dest):
    return Path(dest) / FOLDER


# ---- status -----------------------------------------------------------------------------------------------------

class Status:
    """status.json, written whole each time (os.replace), so the game never reads half a file."""

    def __init__(self, dest, local=''):
        self.path = folder(dest) / STATUS
        self.fields = {'format': FORMAT, 'state': 'checking', 'local': local, 'latest': '', 'url': '', 'done': 0,
                       'size': 0, 'full_only': 0, 'error': '', 'time': 0}
        self.last = 0.0

    def set(self, force=True, **fields):
        self.fields.update(fields)
        now = time.monotonic()
        if not force and now - self.last < PROGRESS_SECONDS:
            return
        self.last = now
        self.fields['time'] = int(time.time())
        self.path.parent.mkdir(parents=True, exist_ok=True)
        tmp = self.path.with_name(STATUS + '.tmp')
        tmp.write_text(json.dumps(self.fields, ensure_ascii=True) + '\n', encoding='utf-8', newline='\n')
        os.replace(tmp, self.path)


def read_status(dest):
    try:
        data = json.loads((folder(dest) / STATUS).read_text(encoding='utf-8'))
    except (OSError, ValueError):
        return {}
    return data if isinstance(data, dict) else {}


# ---- lock -------------------------------------------------------------------------------------------------------

class Lock:
    """An exclusive lock on build-cache/update/lock that the OS drops when the process ends, however it ends."""

    def __init__(self, dest):
        path = folder(dest) / 'lock'
        path.parent.mkdir(parents=True, exist_ok=True)
        self.f = open(path, 'a+b')
        try:
            if os.name == 'nt':
                import msvcrt
                self.f.seek(0)
                msvcrt.locking(self.f.fileno(), msvcrt.LK_NBLCK, 1)
            else:
                import fcntl
                fcntl.flock(self.f.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
        except OSError:
            self.f.close()
            raise

    def close(self):
        self.f.close()   # closing the file releases the lock on both systems


# ---- the release ------------------------------------------------------------------------------------------------

def update_asset(release):
    """The small update download of a release answer: {'name', 'url', 'size', 'sha256'} or None. sha256 is '' when
    GitHub lists no digest for it."""
    for asset in release.get('assets') or ():
        if not isinstance(asset, dict):
            continue
        name = str(asset.get('name') or '')
        url = str(asset.get('browser_download_url') or '')
        if not ASSET.search(name) or not url.startswith('https://'):
            continue
        size = asset.get('size')
        if type(size) is not int or size <= 0 or size > MAX_DOWNLOAD:
            continue
        digest = str(asset.get('digest') or '')
        sha = digest[7:].lower() if digest.lower().startswith('sha256:') else ''
        if sha and not re.fullmatch(r'[0-9a-f]{64}', sha):
            continue
        return {'name': name, 'url': url, 'size': size, 'sha256': sha}
    return None


def staged_version(dest):
    """The release of the staged setup folder, '' when there is none."""
    stage = folder(dest) / STAGE
    if not layouts.is_release(stage):
        return ''
    try:
        return (stage / 'VERSION').read_text(encoding='utf-8').strip()
    except OSError:
        return ''


def clean(dest, keep_stage=False):
    """Remove what an earlier command left: partial downloads, the zip, and the staged setup unless keep_stage. A file
    still open (the staged setup's window running) stays for the next run."""
    base = folder(dest)
    if not base.is_dir():
        return
    for p in base.iterdir():
        if p.name.endswith(('.zip', '.zip.part')):
            try:
                p.unlink()
            except OSError:
                pass
    if not keep_stage:
        shutil.rmtree(base / STAGE, ignore_errors=True)


# ---- download and stage -----------------------------------------------------------------------------------------

def download(asset, target, status, opener=urllib.request.urlopen):
    """asset's file into target, checked against its size and SHA-256 (when GitHub gave one)."""
    part = target.with_name(target.name + '.part')
    request = urllib.request.Request(asset['url'], headers={'User-Agent': 'TotK-Setup'})
    h, done = hashlib.sha256(), 0
    status.set(state='downloading', done=0, size=asset['size'])
    with opener(request, timeout=DOWNLOAD_TIMEOUT) as response, open(part, 'wb') as out:
        while True:
            block = response.read(CHUNK)
            if not block:
                break
            done += len(block)
            if done > asset['size']:
                break
            h.update(block)
            out.write(block)
            status.set(force=False, done=done)
    if done != asset['size']:
        part.unlink(missing_ok=True)
        raise UpdateError(f'the download has {done} bytes, GitHub lists {asset["size"]}')
    if asset['sha256'] and h.hexdigest() != asset['sha256']:
        part.unlink(missing_ok=True)
        raise UpdateError('the download does not match the SHA-256 GitHub lists for it')
    os.replace(part, target)
    status.set(done=done)


def safe_member(name):
    """The relative path of a zip member, or None when it would leave the folder it is unpacked into."""
    if not name or '\\' in name or name.startswith('/'):
        return None
    path = PurePosixPath(name)
    if path.is_absolute() or '..' in path.parts or (path.parts and ':' in path.parts[0]):
        return None
    return path


def link_tree(src, dst, items):
    """dst as a copy of the release folder items of src: hard links where the file system allows them, else copies."""
    files = manifest_reader.kit_files(src, items)
    listed = src / manifest_reader.NAME
    if listed.is_file():
        files.append(listed)
    for f in files:
        rel = f.relative_to(src)
        out = dst / rel
        out.parent.mkdir(parents=True, exist_ok=True)
        try:
            os.link(f, out)
        except OSError:
            shutil.copy2(f, out)


def unpack(zip_path, stage):
    """The update download over stage. A member replaces the file there: the old name is unlinked first, so a file
    hard-linked to the build kit keeps its contents in the kit."""
    with zipfile.ZipFile(zip_path) as z:
        members = []
        for info in z.infolist():
            if info.is_dir():
                continue
            rel = safe_member(info.filename)
            if rel is None:
                raise UpdateError(f'the download names a file outside its folder: {info.filename!r}')
            members.append((info, rel))
        for info, rel in members:
            out = stage.joinpath(*rel.parts)
            out.parent.mkdir(parents=True, exist_ok=True)
            if out.exists() or out.is_symlink():
                out.unlink()
            with z.open(info) as src, open(out, 'wb') as dst:   # the zip checks each member's CRC as it reads
                shutil.copyfileobj(src, dst, CHUNK)


def toolchain_problem(stage):
    """None when the staged setup holds the files its update-manifest.json expects at the sizes it names, else a
    line for the status. The setup's check step hashes them again (steps.py update_base_problem); this cheaper look
    sends a kit that cannot take the download to the full setup before the game closes for it."""
    try:
        record = json.loads((stage / UPDATE_MANIFEST).read_text(encoding='utf-8'))
        expect = record['expect']
        if not isinstance(expect, dict):
            raise ValueError
    except FileNotFoundError:
        return None   # a full setup's files: nothing assumed of the kit
    except (OSError, ValueError, KeyError, TypeError):
        return 'the update download has no readable update-manifest.json'
    for rel, want in expect.items():
        path = safe_member(rel)
        if path is None or not isinstance(want, dict):
            return f'update-manifest.json names {rel!r}'
        try:
            size = stage.joinpath(*path.parts).stat().st_size
        except OSError:
            return f'the build kit lacks {rel}'
        if size != want.get('size'):
            return f'the build kit has another {rel}'
    return None


def stage_update(root, dest, zip_path):
    """The staged setup: a hard-linked copy of root (the build kit) with the download over it. Raises UpdateError."""
    stage = folder(dest) / STAGE
    shutil.rmtree(stage, ignore_errors=True)
    if stage.exists():
        raise UpdateError(f'{stage} is in use')
    link_tree(root, stage, layouts.KIT_ITEMS)
    unpack(zip_path, stage)
    if not layouts.is_release(stage):
        raise UpdateError('the staged setup is not a release folder')
    return stage


# ---- commands ---------------------------------------------------------------------------------------------------

def local_release(root):
    try:
        return (Path(root) / 'VERSION').read_text(encoding='utf-8').strip()
    except OSError:
        return ''


def supported(layout):
    """Why this setup cannot update the install in place, or None. A source build updates with git; the Linux
    release is one AppImage file, replaced as a whole. Under RecompLauncher the launcher installs every release."""
    if updatecheck.launcher_managed():
        return 'RecompLauncher keeps the game up to date'
    if layout.dev:
        return 'a source build: update it with git'
    if not layouts.uses_kit(layout):
        return 'this release updates by replacing the AppImage'
    return None


def check(root, dest, opener=urllib.request.urlopen, fetch=True):
    """The latest release against the kit's: writes status.json and returns (status, release answer or None, asset)."""
    local = local_release(root)
    status = Status(dest, local)
    status.set(state='checking')
    try:
        release = updatecheck.latest_answer(opener=opener)
    except Exception as e:   # no network, a proxy, a rate limit, a broken answer
        status.set(state='error', error=f'GitHub did not answer: {e}'[:300])
        return status, None, None
    tag = str(release.get('tag_name') or '')
    latest = tag.lstrip('vV')
    url = str(release.get('html_url') or updatecheck.RELEASES_URL)
    if not url.startswith('https://'):
        url = updatecheck.RELEASES_URL
    asset = update_asset(release)
    status.set(state='available' if updatecheck.newer(local, latest) else 'current', latest=latest, url=url,
               full_only=0 if asset else 1, error='')
    if status.fields['state'] == 'current':
        status.set(full_only=0)
    return status, release, asset


def prepare(root, dest, opener=urllib.request.urlopen):
    status, release, asset = check(root, dest, opener)
    if status.fields['state'] != 'available':
        return status
    latest = status.fields['latest']
    if staged_version(dest) == latest or updatecheck.version_tuple(staged_version(dest)) == \
            updatecheck.version_tuple(latest):
        status.set(state='ready')
        return status
    if asset is None:   # the release ships the full setup only
        return status
    zip_path = folder(dest) / asset['name']
    try:
        download(asset, zip_path, status, opener)
        status.set(state='staging')
        stage = stage_update(Path(root), Path(dest), zip_path)
        problem = toolchain_problem(stage)
        if problem:
            shutil.rmtree(stage, ignore_errors=True)
            status.set(state='available', full_only=1, error=problem)
            return status
    except (OSError, UpdateError, zipfile.BadZipFile, ValueError) as e:
        clean(dest)
        status.set(state='error', error=str(e)[:300])
        return status
    finally:
        try:
            zip_path.unlink(missing_ok=True)
        except OSError:
            pass
    status.set(state='ready', error='')
    return status


def wait_for_exit(pid, seconds=WAIT_SECONDS):
    """True once process pid is gone (or never was), False when it still runs after seconds."""
    if pid <= 0:
        return True
    if os.name == 'nt':
        import ctypes
        from ctypes import wintypes
        kernel = ctypes.WinDLL('kernel32', use_last_error=True)
        kernel.OpenProcess.restype = wintypes.HANDLE
        kernel.OpenProcess.argtypes = (wintypes.DWORD, wintypes.BOOL, wintypes.DWORD)
        kernel.WaitForSingleObject.argtypes = (wintypes.HANDLE, wintypes.DWORD)
        kernel.CloseHandle.argtypes = (wintypes.HANDLE,)
        handle = kernel.OpenProcess(0x00100000, False, pid)   # SYNCHRONIZE
        if not handle:
            return True
        try:
            return kernel.WaitForSingleObject(handle, int(seconds * 1000)) == 0
        finally:
            kernel.CloseHandle(handle)
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        try:
            os.kill(pid, 0)
        except ProcessLookupError:
            return True
        except PermissionError:
            pass
        time.sleep(0.2)
    return False


def window_command(stage, dest):
    """The staged setup's window in its rebuild mode on dest (installer/gui.py --rebuild, steps.py REBUILD_BOOT): it
    runs the install at once and starts the game again when it succeeds."""
    from .steps import REBUILD_BOOT
    python = layouts.release_python(stage)
    if os.name == 'nt' and python.with_name('pythonw.exe').is_file():
        python = python.with_name('pythonw.exe')
    cmd = [str(python), '-c', REBUILD_BOOT, str(stage), '--root', str(stage), '--rebuild', str(dest)]
    try:   # the title flag, when the staged release's window knows it: an unknown one would stop the window
        if '--self-update' in (stage / 'installer' / 'gui.py').read_text(encoding='utf-8'):
            cmd.append('--self-update')
    except OSError:
        pass
    return cmd


def apply(dest, pid, popen=subprocess.Popen, wait=wait_for_exit):
    """Start the staged setup's window once the game has exited. Returns the exit code."""
    dest = Path(dest).resolve()
    # apply runs from the staged setup itself (runtime/update.c), so the install's release is its build kit's
    installed = local_release(layouts.kit_folder(dest))
    status = Status(dest, installed)
    status.fields.update({k: v for k, v in read_status(dest).items() if k in status.fields and k != 'local'})
    stage = folder(dest) / STAGE
    version = staged_version(dest)
    if not version or not updatecheck.newer(installed, version):
        status.set(state='error', error='no staged update newer than this install')
        return 1
    if not wait(pid):
        status.set(state='ready', error='the game did not exit in time; the update waits for the next start')
        return 1
    flags = 0
    if os.name == 'nt':
        flags = subprocess.DETACHED_PROCESS | subprocess.CREATE_NEW_PROCESS_GROUP
    try:
        popen(window_command(stage, dest), cwd=str(dest), creationflags=flags, close_fds=True,
              stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    except OSError as e:
        status.set(state='error', error=f'the setup window did not start: {e}'[:300])
        return 1
    status.set(state='installing')
    return 0


def main(argv=None):
    ap = argparse.ArgumentParser(prog='python -m installer.selfupdate', description=__doc__.splitlines()[0])
    ap.add_argument('command', choices=('check', 'prepare', 'apply'))
    ap.add_argument('--dest', type=Path, required=True, help='install folder')
    ap.add_argument('--root', type=Path, help='release folder (default: the folder above installer/)')
    ap.add_argument('--pid', type=int, default=0, help='apply: the game process to wait for')
    args = ap.parse_args(argv)
    dest = args.dest.resolve()
    layout = layouts.find(args.root)
    why = supported(layout)
    if why:
        Status(dest, layout.release).set(state='unsupported', error=why)
        return 1
    try:
        lock = Lock(dest)
    except OSError:
        return 0   # another command runs: its status is what the menu shows
    try:
        if args.command == 'apply':
            return apply(dest, args.pid)
        # a staged setup the install already runs (the update finished) or an older one goes before a new check
        version = staged_version(dest)
        keep = bool(version) and updatecheck.newer(local_release(layout.root), version)
        clean(dest, keep_stage=keep)
        if args.command == 'check':
            status, _, _ = check(layout.root, dest)
            if keep and status.fields['state'] == 'available' and \
                    updatecheck.version_tuple(version) == updatecheck.version_tuple(status.fields['latest']):
                status.set(state='ready')
        else:
            prepare(layout.root, dest)
        return 0
    finally:
        lock.close()


if __name__ == '__main__':
    sys.exit(main())
