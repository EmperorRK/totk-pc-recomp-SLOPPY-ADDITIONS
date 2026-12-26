"""In-game updates: the settings menu's Updates rows (runtime/update.c) run this with the build kit's Python.

    check   --dest DIR             ask GitHub for the latest release (updatecheck.py) and write the answer, with the
                                   changes of every release since the installed one
    prepare --dest DIR             check, and when a release is newer, fetch the files of its download that differ
                                   from the build kit's and stage the release
    apply   --dest DIR --pid N     wait until the game (process N) has exited, then start the staged setup's window in
                                   its rebuild mode on DIR: it installs the release and starts the game again

A release ships one Windows download, SLOPPY-ADDITIONS-<version>-windows.zip: the whole setup folder. The staged setup
is a copy of the install's build kit (<install>/build-kit, installer/layout.py), its files hard-linked so it costs no
space, with every file of the new release that differs from the kit's written over it. The release's
release-files.json (tools/release_manifest.py) names each file's size and SHA-256, so the kit's files are compared
without downloading anything; GitHub serves its downloads in byte ranges, so only the zip's directory and the members
that differ are fetched (RangeFile): an update that changes the port's code costs tens of MB, not the whole zip. A
server that answers a range request with the whole file gets the whole zip downloaded and checked against its
SHA-256 instead. Every file written is unlinked first, so the kit's own copy is never written through the link; files
the new release no longer has leave the staged copy. The staged setup then runs as any setup folder does, and its kit
step copies it into build-kit. The kit cannot run the update itself, as the kit step replaces the folder its Python
runs from.

Releases up to 1.3.7 also shipped a small -update-windows.zip, which their in-game update downloads; a release without
the full download is still updated from it (update-manifest.json then makes the check step refuse it when the kit's
toolchain is not the one the release was built with, steps.py update_base_problem).

Everything lives in <install>/build-cache/update/:

    status.json     what the menu shows, replaced atomically on every change:
                    {"format": 1, "state": "...", "local": "1.3.5.2", "latest": "1.3.6", "url": "<release page>",
                     "done": bytes, "size": bytes, "full_only": 0|1, "error": "...", "time": unix seconds}
                    state: checking, current, available, downloading, staging, ready, installing (apply started
                    the setup window), error, unsupported.
                    full_only 1: the release has no download this update can use, or this kit cannot take its old
                    small download: the release page has the full setup.
    notes.txt       the changes of every release newer than the installed one up to the latest, newest first, as
                    plain UTF-8 text for the menu's What's new row (updatecheck.notes_since); each release starts with
                    a line "== <version> (<date>)". Written by check when a newer release is found and kept after the
                    update, so the first start of the new release can still show it.
    setup/          the staged setup folder (a release folder, layout.is_release) while state is ready
    setup-2/ ...    used in its place (up to setup-9) when Windows will not delete what an earlier update left in
                    setup/; every later command tries to delete the leftovers again (clean)
    stage.txt       the name of the staged folder when it is not setup (stage_folder, runtime/update.c stage_name)
    lock            held while a command runs, so the menu's button and the start's automatic check never overlap
    *.zip.part      a download in progress

Every failure is also appended to <install>/logs/update-fail.log (log_failure), next to the game's totk.log: the time,
the step that failed, the releases involved, the reason the menu shows and, for an exception, its traceback. The
status line keeps only the last answer; the log keeps the history, so a player can send why an update keeps failing.
The game (runtime/update.c update_fail_log) adds the failures only it sees: a command that never started or died
without a word, and an install that never finished; the setup window adds a self-update install that failed
(installer/gui.py note_update_failure).

A newer release is one whose number is higher than the kit's VERSION (updatecheck.newer). A whole download is checked
against the size and the SHA-256 GitHub lists for it (the asset's digest) before anything is unpacked. Fetched in
ranges, each member is checked against its CRC and, for the files release-files.json lists, against their SHA-256.
Member names may not leave the staged folder. Standard library only: the release's Python carries no HTTP library
beyond urllib.
"""
import argparse
import hashlib
import json
import os
import re
import shutil
import stat
import subprocess
import sys
import time
import traceback
import urllib.error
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
STAGES = (STAGE,) + tuple(f'{STAGE}-{n}' for n in range(2, 10))   # the later ones when an earlier one is stuck
STAGE_NAME = 'stage.txt'
NOTES = 'notes.txt'
NOTES_MAX = 48 << 10             # the menu shows the notes as one description; older releases past this are cut
ASSET = re.compile(r'-update-windows\.zip$', re.IGNORECASE)   # the small download of releases up to 1.3.7
FULL_ASSET = re.compile(r'-windows\.zip$', re.IGNORECASE)     # the release's one Windows download (not ASSET)
UPDATE_MANIFEST = 'update-manifest.json'
MAX_DOWNLOAD = 2 << 30           # the full download is about 200 MB; anything this large is not it
RANGE_BLOCK = 8 << 20            # the most one range request asks for: few requests, little fetched past a member
DOWNLOAD_TIMEOUT = 30.0
CHUNK = 1 << 20
PROGRESS_SECONDS = 0.5
FAIL_LOG = Path('logs', 'update-fail.log')   # in the install folder, beside totk.log (runtime/logfile.c log_file_open)
FAIL_LOG_MAX = 256 << 10         # past this the oldest half of the log goes
WAIT_SECONDS = 120.0             # how long apply waits for the game to exit


class UpdateError(Exception):
    pass


def folder(dest):
    return Path(dest) / FOLDER


# ---- failure log ------------------------------------------------------------------------------------------------

# The step a failure happened in, from the state status.json had just before it.
STEP_OF_STATE = {'checking': 'check', 'available': 'download', 'downloading': 'download', 'staging': 'staging',
                 'ready': 'install', 'installing': 'install'}


def log_failure(dest, step, reason, local='', latest='', detail=''):
    """Append one entry to <dest>/logs/update-fail.log. detail (a traceback) follows the reason, indented. The log
    is a courtesy: a folder that refuses it changes nothing about the update."""
    head = time.strftime('%Y-%m-%d %H:%M:%S') + f'  {step} failed'
    if local or latest:
        head += f'  (installed {local or "?"}, latest {latest or "?"})'
    text = f'== {head}\n   {reason.strip() or "no reason given"}\n'
    if detail:
        text += ''.join(f'   | {line}\n' for line in detail.rstrip().splitlines())
    path = Path(dest) / FAIL_LOG
    try:
        path.parent.mkdir(parents=True, exist_ok=True)
        try:
            old = path.read_text(encoding='utf-8', errors='replace')
        except FileNotFoundError:
            old = ''
        if len(old.encode('utf-8')) + len(text.encode('utf-8')) > FAIL_LOG_MAX:
            cut = old.find('\n== ', len(old) // 2)   # whole entries only
            old = old[cut + 1:] if cut >= 0 else ''
            path.write_text(old + text, encoding='utf-8', newline='\n')
        else:
            with open(path, 'a', encoding='utf-8', newline='\n') as f:
                f.write(text)
    except OSError:
        pass


def exception_detail():
    """The traceback of the exception being handled, '' outside an except block."""
    return traceback.format_exc() if sys.exc_info()[0] is not None else ''


# ---- status -----------------------------------------------------------------------------------------------------

class Status:
    """status.json, written whole each time (os.replace), so the game never reads half a file."""

    def __init__(self, dest, local=''):
        self.dest = Path(dest)
        self.path = folder(dest) / STATUS
        self.fields = {'format': FORMAT, 'state': 'checking', 'local': local, 'latest': '', 'url': '', 'done': 0,
                       'size': 0, 'full_only': 0, 'error': '', 'time': 0}
        self.last = 0.0

    def set(self, force=True, **fields):
        before_state, before_error = self.fields['state'], self.fields['error']
        self.fields.update(fields)
        # A new error (state error, or a release this kit cannot take: full_only with a reason) goes to the failure
        # log, with the traceback when it is set from an except block. "unsupported" is no failure: the menu says why.
        error = str(self.fields['error'] or '')
        state = self.fields['state']
        if error and state != 'unsupported' and \
                (error != before_error or (state == 'error' and before_state != 'error')):
            step = STEP_OF_STATE.get(before_state, before_state or 'update')
            log_failure(self.dest, step, error, self.fields['local'], self.fields['latest'], exception_detail())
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

def release_assets(release):
    """The downloads of a release answer that can be fetched: {'name', 'url', 'size', 'sha256'} each. sha256 is ''
    when GitHub lists no digest for it."""
    for asset in release.get('assets') or ():
        if not isinstance(asset, dict):
            continue
        name = str(asset.get('name') or '')
        url = str(asset.get('browser_download_url') or '')
        if not url.startswith('https://'):
            continue
        size = asset.get('size')
        if type(size) is not int or size <= 0 or size > MAX_DOWNLOAD:
            continue
        digest = str(asset.get('digest') or '')
        sha = digest[7:].lower() if digest.lower().startswith('sha256:') else ''
        if sha and not re.fullmatch(r'[0-9a-f]{64}', sha):
            continue
        yield {'name': name, 'url': url, 'size': size, 'sha256': sha}


def update_asset(release):
    """The small update download of a release up to 1.3.7, or None."""
    return next((a for a in release_assets(release) if ASSET.search(a['name'])), None)


def full_asset(release):
    """The release's one Windows download, the whole setup folder, or None."""
    return next((a for a in release_assets(release) if FULL_ASSET.search(a['name']) and not ASSET.search(a['name'])),
                None)


def make_writable(path):
    """Clear the read-only flag, which stops Windows from deleting a file or folder."""
    os.chmod(path, os.stat(path).st_mode | stat.S_IWRITE)


def unlink(path):
    """Delete a file, a read-only one too."""
    try:
        path.unlink()
    except PermissionError:
        make_writable(path)
        path.unlink()


def remove_tree(path):
    """Delete a folder with everything that can be deleted in it, read-only files too. Returns None once it is gone,
    else the first error: what Windows said and the file it said it about."""
    errors = []

    def failed(func, name, exc):
        if isinstance(exc, FileNotFoundError):
            return
        if func in (os.unlink, os.rmdir) and isinstance(exc, PermissionError):
            try:
                make_writable(name)
                func(name)
                return
            except OSError as e:
                exc = e
        errors.append(exc)

    try:   # first, so a folder that is only partly deleted never passes for a staged release
        unlink(path / 'VERSION')
    except OSError:
        pass   # not there, or the deletion below reports it
    shutil.rmtree(path, onexc=failed)
    if not os.path.lexists(path):
        return None
    return str(errors[0]) if errors else f'{path} is still there after it was deleted'


def stage_folder(dest):
    """The staged setup's folder: the one stage.txt names, else setup."""
    base = folder(dest)
    try:
        name = (base / STAGE_NAME).read_text(encoding='utf-8').strip()
    except (OSError, UnicodeDecodeError):
        name = STAGE
    return base / (name if name in STAGES else STAGE)


def new_stage(dest, local='', latest=''):
    """A folder name that is free for a new staged setup, recorded in stage.txt: setup, or the next one when something
    in it cannot be deleted. The reason goes to the failure log, and the update goes on. Raises UpdateError."""
    base, first = folder(dest), None
    for name in STAGES:
        stage = base / name
        problem = remove_tree(stage)
        if problem is None:
            if name == STAGE:
                (base / STAGE_NAME).unlink(missing_ok=True)
            else:
                (base / STAGE_NAME).write_text(name + '\n', encoding='utf-8', newline='\n')
                log_failure(dest, 'cleanup', f'an earlier update left a folder that cannot be deleted: {first}\n'
                                             f'   this update goes on in {stage}', local, latest)
            return stage
        first = first or problem
    raise UpdateError(f'the folders earlier updates left cannot be deleted: {first}')


def staged_version(dest):
    """The release of the staged setup folder, '' when there is none."""
    stage = stage_folder(dest)
    if not layouts.is_release(stage):
        return ''
    try:
        return (stage / 'VERSION').read_text(encoding='utf-8').strip()
    except OSError:
        return ''


def clean(dest, keep_stage=False):
    """Remove what an earlier command left: partial downloads, the zip, and every staged setup but, with keep_stage, the
    current one. A file still open (the staged setup's window running) stays for the next run."""
    base = folder(dest)
    if not base.is_dir():
        return
    for p in base.iterdir():
        if p.name.endswith(('.zip', '.zip.part')):
            try:
                p.unlink()
            except OSError:
                pass
    current = stage_folder(dest) if keep_stage else None
    for name in STAGES:
        if base / name != current:
            remove_tree(base / name)
    if not keep_stage:
        try:
            (base / STAGE_NAME).unlink(missing_ok=True)
        except OSError:
            pass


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
                unlink(out)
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
    stage = new_stage(dest)
    link_tree(root, stage, layouts.KIT_ITEMS)
    unpack(zip_path, stage)
    if not layouts.is_release(stage):
        raise UpdateError('the staged setup is not a release folder')
    return stage


# ---- the full download, fetched in ranges -----------------------------------------------------------------------

class NoRanges(Exception):
    """The server answered a range request with something else than that range (the whole file, another size)."""


class RangeFile:
    """A read-only, seekable file over an HTTPS download that fetches the bytes it is asked for with range requests,
    so zipfile can read a remote zip's directory and single members. Each request asks for at least RANGE_BLOCK
    bytes, up to `limit` (set by the caller to the end of the members it is about to read), so a run of small members
    costs one request and nothing past it is fetched. GitHub's download link redirects to a signed address; that
    address is used for the next requests while it works, and the link is asked again when it stops working."""

    def __init__(self, url, size, opener=urllib.request.urlopen, progress=None):
        self.url, self.size, self.opener, self.progress = url, size, opener, progress
        self.direct = None
        self.pos = 0
        self.limit = size
        self.buf, self.buf_start = b'', 0
        self.fetched = 0

    def seekable(self):
        return True

    def readable(self):
        return True

    def tell(self):
        return self.pos

    def seek(self, offset, whence=0):
        base = (0, self.pos, self.size)[whence]
        self.pos = max(0, base + offset)
        return self.pos

    def close(self):
        self.buf = b''

    def read(self, n=-1):
        if n is None or n < 0:
            n = self.size - self.pos
        n = max(0, min(n, self.size - self.pos))
        out = bytearray()
        while n > 0:
            if not self.buf_start <= self.pos < self.buf_start + len(self.buf):
                ahead = self.limit if self.limit > self.pos else self.size
                end = min(self.size, max(self.pos + n, min(self.pos + RANGE_BLOCK, ahead)))
                self.buf, self.buf_start = self.get(self.pos, end), self.pos
            chunk = self.buf[self.pos - self.buf_start:self.pos - self.buf_start + n]
            out += chunk
            self.pos += len(chunk)
            n -= len(chunk)
        return bytes(out)

    def get(self, start, end):
        """Bytes start..end-1 of the download."""
        for url in ([self.direct] if self.direct else []) + [self.url]:
            request = urllib.request.Request(url, headers={'User-Agent': 'TotK-Setup',
                                                           'Range': f'bytes={start}-{end - 1}'})
            try:
                with self.opener(request, timeout=DOWNLOAD_TIMEOUT) as response:
                    code = getattr(response, 'status', None)
                    headers = getattr(response, 'headers', None) or {}
                    total = (headers.get('Content-Range') or '').rpartition('/')[2]
                    if code != 206 or (total and total != str(self.size)):
                        raise NoRanges(f'the server answered a range request with {code}')
                    data = response.read(end - start + 1)
                    final = getattr(response, 'url', '') or ''
            except urllib.error.HTTPError:
                if url == self.url:
                    raise
                self.direct = None   # the signed address expired: ask the download link again
                continue
            if len(data) != end - start:
                raise UpdateError(f'a range request returned {len(data)} bytes, not {end - start}')
            if final.startswith('https://') and final != self.url:
                self.direct = final
            self.fetched += len(data)
            if self.progress:
                self.progress(self.fetched)
            return data
        raise UpdateError('the download link did not answer')


def zip_members(z):
    """[(info, relative path)] of the zip's files. The full download holds the setup folder under one top folder
    (tools/make_custom_setup.py write_zip), which is dropped; a zip without one is taken as it is."""
    infos = [i for i in z.infolist() if not i.is_dir()]
    tops = {i.filename.split('/', 1)[0] for i in infos}
    prefix = next(iter(tops)) + '/' if len(tops) == 1 and all('/' in i.filename for i in infos) else ''
    members = []
    for info in infos:
        rel = safe_member(info.filename[len(prefix):])
        if rel is None:
            raise UpdateError(f'the download names a file outside its folder: {info.filename!r}')
        members.append((info, rel))
    return members


def same_file(path, want, cache):
    """Whether path holds the file release-files.json describes as want ({'size', 'sha256'})."""
    try:
        if not isinstance(want, dict) or path.stat().st_size != want.get('size'):
            return False
    except OSError:
        return False
    key = str(path)
    if key not in cache:
        cache[key] = manifest_reader.sha256_file(path)
    return cache[key] == want.get('sha256')


def stage_full(root, dest, z, status, fetcher=None):
    """The staged setup from the full download z (a ZipFile, over a RangeFile fetcher or a local file): a hard-linked
    copy of root (the build kit), the files the release dropped removed, and every member whose file differs from the
    kit's written over it. Raises UpdateError."""
    members = zip_members(z)
    by_rel = {rel.as_posix(): (info, rel) for info, rel in members}
    if manifest_reader.NAME not in by_rel:
        raise UpdateError(f'the download has no {manifest_reader.NAME}')
    # Where each member's bytes end in the zip: the next member's header, or the directory after the last one. A run
    # of members that are all needed is fetched as one span (RangeFile.limit).
    order = sorted(info.header_offset for info, _ in members)
    ends = dict(zip(order, order[1:] + [z.start_dir]))
    listing = by_rel[manifest_reader.NAME][0]
    if fetcher is not None:
        fetcher.limit = ends[listing.header_offset]
    try:
        record = json.loads(z.read(listing).decode('utf-8'))
        listed = record['files']
        if not isinstance(listed, dict):
            raise ValueError
    except (ValueError, KeyError, TypeError, UnicodeDecodeError) as e:
        raise UpdateError(f'the download has no readable {manifest_reader.NAME}') from e
    cache = {}
    need = [(info, rel) for info, rel in members
            if not same_file(root.joinpath(*rel.parts), listed.get(rel.as_posix()), cache)]
    needed = {info.header_offset for info, _ in need}
    run_end = {}
    for offset in reversed(order):
        nxt = ends[offset]
        run_end[offset] = run_end.get(nxt, nxt) if nxt in needed else nxt
    if fetcher is not None:
        status.set(state='downloading', done=fetcher.fetched,
                   size=fetcher.fetched + sum(ends[o] - o for o in needed))
    stage = new_stage(dest, status.fields['local'], status.fields['latest'])
    link_tree(root, stage, layouts.KIT_ITEMS)
    keep = set(by_rel)
    for f in [p for p in stage.rglob('*') if p.is_file()]:
        if f.relative_to(stage).as_posix() not in keep:
            unlink(f)
    for info, rel in sorted(need, key=lambda m: m[0].header_offset):
        if fetcher is not None:
            fetcher.limit = run_end[info.header_offset]
        out = stage.joinpath(*rel.parts)
        out.parent.mkdir(parents=True, exist_ok=True)
        if out.exists() or out.is_symlink():
            unlink(out)
        h = hashlib.sha256()
        with z.open(info) as src, open(out, 'wb') as dst:   # the zip checks each member's CRC as it reads
            for block in iter(lambda: src.read(CHUNK), b''):
                h.update(block)
                dst.write(block)
        want = listed.get(rel.as_posix())
        if isinstance(want, dict) and h.hexdigest() != want.get('sha256'):
            raise UpdateError(f'{rel.as_posix()} does not match the SHA-256 its release lists')
    if not layouts.is_release(stage):
        raise UpdateError('the staged setup is not a release folder')
    return stage, len(need)


def prepare_full(root, dest, asset, status, opener=urllib.request.urlopen):
    """Stage the release from its full download, fetched in ranges, or whole when the server does not serve ranges.
    Raises UpdateError, NoRanges is handled here."""
    fetcher = RangeFile(asset['url'], asset['size'], opener,
                        progress=lambda done: status.set(force=False, done=min(done, status.fields['size'] or done)))
    status.set(state='downloading', done=0, size=asset['size'])
    try:
        with zipfile.ZipFile(fetcher) as z:
            return stage_full(Path(root), Path(dest), z, status, fetcher)
    except NoRanges:
        pass
    zip_path = folder(dest) / asset['name']
    try:
        download(asset, zip_path, status, opener)
        status.set(state='staging')
        with zipfile.ZipFile(zip_path) as z:
            return stage_full(Path(root), Path(dest), z, status)
    finally:
        try:
            zip_path.unlink(missing_ok=True)
        except OSError:
            pass


# ---- release notes ----------------------------------------------------------------------------------------------

def write_notes(dest, local, latest, opener=urllib.request.urlopen):
    """notes.txt with the changes of every release after local up to latest; left as it is when the list could not
    be read, so an offline check does not wipe notes an earlier one wrote."""
    entries = updatecheck.notes_since(updatecheck.release_list(opener=opener), local, latest)
    if not entries:
        return
    text = ''
    for version, date, changes in entries:
        block = f'== {version}' + (f' ({date})' if date else '') + f'\n{changes}\n\n'
        if text and len((text + block).encode('utf-8')) > NOTES_MAX:
            break
        text += block
    path = folder(dest) / NOTES
    try:
        path.parent.mkdir(parents=True, exist_ok=True)
        tmp = path.with_name(NOTES + '.tmp')
        tmp.write_text(text.strip() + '\n', encoding='utf-8', newline='\n')
        os.replace(tmp, path)
    except OSError:
        pass   # the notes are a courtesy: the update goes on without them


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
    """The latest release against the kit's: writes status.json (and notes.txt when a newer release is found and
    fetch is set) and returns (status, release answer or None, (full download, small download))."""
    local = local_release(root)
    before = read_status(dest)   # what the last command left: the release an in-game update staged
    status = Status(dest, local)
    status.set(state='checking')
    try:
        release = updatecheck.latest_answer(opener=opener)
    except Exception as e:   # no network, a proxy, a rate limit, a broken answer
        status.set(state='error', error=f'GitHub did not answer: {e}'[:300])
        return status, None, (None, None)
    tag = str(release.get('tag_name') or '')
    latest = tag.lstrip('vV')
    url = str(release.get('html_url') or updatecheck.RELEASES_URL)
    if not url.startswith('https://'):
        url = updatecheck.RELEASES_URL
    full, small = full_asset(release), update_asset(release)
    status.set(state='available' if updatecheck.newer(local, latest) else 'current', latest=latest, url=url,
               full_only=0 if full or small else 1, error='')
    if status.fields['state'] == 'current':
        status.set(full_only=0)
    if not fetch:
        return status, release, (full, small)
    if status.fields['state'] == 'available':
        write_notes(dest, local, latest, opener)
    else:
        # The first check after an in-game update (runtime/update.c update_boot): the kit that staged it may predate
        # the notes, so the installed release's own notes are written now, from the release it replaced.
        old = str(before.get('local') or '')
        if before.get('state') in ('ready', 'installing') and \
                updatecheck.version_tuple(before.get('latest')) == updatecheck.version_tuple(local) and \
                updatecheck.newer(old, local):
            write_notes(dest, old, local, opener)
    return status, release, (full, small)


def prepare_small(root, dest, asset, status, opener=urllib.request.urlopen):
    """Stage the release from its small update download (releases up to 1.3.7). Returns the toolchain problem that
    sends the kit to the full setup, or None."""
    zip_path = folder(dest) / asset['name']
    try:
        download(asset, zip_path, status, opener)
        status.set(state='staging')
        stage = stage_update(Path(root), Path(dest), zip_path)
        problem = toolchain_problem(stage)
        if problem:
            remove_tree(stage)
        return problem
    finally:
        try:
            zip_path.unlink(missing_ok=True)
        except OSError:
            pass


def prepare(root, dest, opener=urllib.request.urlopen):
    status, release, (full, small) = check(root, dest, opener)
    if status.fields['state'] != 'available':
        return status
    latest = status.fields['latest']
    if staged_version(dest) == latest or updatecheck.version_tuple(staged_version(dest)) == \
            updatecheck.version_tuple(latest):
        status.set(state='ready')
        return status
    if full is None and small is None:   # nothing this update can use: the release page has the setup
        return status
    try:
        try:
            if full is None:
                raise UpdateError('the release has no full download')
            prepare_full(root, dest, full, status, opener)
        except (OSError, UpdateError, zipfile.BadZipFile, ValueError, EOFError):
            if small is None:
                raise
            clean(dest)
            problem = prepare_small(root, dest, small, status, opener)
            if problem:
                status.set(state='available', full_only=1, error=problem)
                return status
    except (OSError, UpdateError, zipfile.BadZipFile, ValueError, EOFError) as e:
        clean(dest)
        status.set(state='error', error=str(e)[:300])
        return status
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


REBUILD_BOOT = (
    "import os, runpy, sys; r = os.path.abspath(sys.argv.pop(1)); sys.path.insert(0, r); "
    "runpy.run_module('installer.gui', run_name='__main__', alter_sys=True)"
)


def window_command(stage, dest):
    """The staged setup's window in its rebuild mode on dest (installer/gui.py --rebuild): it
    runs the install at once and starts the game again when it succeeds."""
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
    stage = stage_folder(dest)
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
    except Exception as e:   # a bug or a case nothing above expects: say so instead of dying silently
        status = Status(dest, local_release(layout.root))
        status.fields.update({k: v for k, v in read_status(dest).items() if k in status.fields and k != 'local'})
        status.set(state='error', error=f'{args.command} stopped: {type(e).__name__}: {e}'[:300])
        return 1
    finally:
        lock.close()


if __name__ == '__main__':
    sys.exit(main())
