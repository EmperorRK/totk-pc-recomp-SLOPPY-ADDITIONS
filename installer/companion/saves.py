"""Shared save access for every companion page: the profile lock, a consistent copy of the committed save, the save
file reader and the backup store listing. Read-only; writers (the save manager, the editor) build on lock().

The lock: the game holds <profile>/.totk.lock from its start to its exit (runtime/platform/win32.c and linux.c
plat_profile_lock): Windows LockFileEx on one byte at offset 0x7ffffffffffffffe, Linux flock. The companion takes the
very same lock, so the game and a companion write can never run together: a busy lock means the game (or another
companion write) runs. Only whether the lock is free is a fact; whether the file exists says nothing.

A consistent copy while the game runs (PLAN-companion 3b item 3): the game swaps a finished commit in with renames
(runtime/fs_host.c "save transactions"), so save/<uid> is always one whole commit, but a copy could straddle a swap.
snapshot() records every file's identity (file id, size, modification time) and the folder's, copies, and checks them
again; any change, or a file that vanished, means a commit landed: it tries again. save-tx/ (the working copy and
staging) is never read.

progress.sav (TotK's game data): a 0x20-byte header (magic 0x01020304, a layout version, the offset where the value
data starts), then 8-byte entries (murmur3 hash of the key, value or offset into the data) in 33 type sections, each
opened by an entry with hash 0, in a fixed order (SECTIONS). Values of a 4-byte type (bool, int, float, enum, uint)
sit in the entry itself. Every key keeps its place: a reader or a writer touches only keys it knows, so keys a mod
added survive. A layout version not in LAYOUTS is read for its header only and never written.
"""
import hashlib
import os
import shutil
import struct
import sys
import tempfile
import time
from pathlib import Path

MAGIC = 0x01020304
MAX_CAPTION = 1 << 20   # caption.sav is about 11 KB
# progress.sav layout versions seen in the game's own saves; the game upgrades an older save when it loads it
LAYOUTS = {0x47e0f4: '1.2.1', 0x49e946: '1.4.x'}
SECTIONS = ('bool', 'bool[]', 'int', 'int[]', 'float', 'float[]', 'enum', 'enum[]', 'vec2', 'vec2[]', 'vec3',
            'vec3[]', 'str16', 'str16[]', 'str32', 'str32[]', 'str64', 'str64[]', 'binary', 'binary[]', 'uint',
            'uint[]', 'int64', 'int64[]', 'uint64', 'uint64[]', 'wstr16', 'wstr16[]', 'wstr32', 'wstr32[]', 'wstr64',
            'wstr64[]', 'bool64key')
INLINE = {'bool', 'int', 'float', 'enum', 'uint'}
LOCK_NAME = '.totk.lock'
LOCK_OFFSET = 0x7ffffffffffffffe


def murmur3(key, seed=0):
    data = key.encode() if isinstance(key, str) else key
    h, c1, c2, n = seed, 0xcc9e2d51, 0x1b873593, len(data) // 4
    for i in range(n):
        k = struct.unpack_from('<I', data, i * 4)[0]
        k = (k * c1) & 0xffffffff
        k = ((k << 15) | (k >> 17)) & 0xffffffff
        h ^= (k * c2) & 0xffffffff
        h = ((h << 13) | (h >> 19)) & 0xffffffff
        h = (h * 5 + 0xe6546b64) & 0xffffffff
    tail, k = data[n * 4:], 0
    for i in reversed(range(len(tail))):
        k ^= tail[i] << (8 * i)
    if tail:
        k = (k * c1) & 0xffffffff
        k = ((k << 15) | (k >> 17)) & 0xffffffff
        h ^= (k * c2) & 0xffffffff
    h ^= len(data)
    h ^= h >> 16
    h = (h * 0x85ebca6b) & 0xffffffff
    h ^= h >> 13
    h = (h * 0xc2b2ae35) & 0xffffffff
    return h ^ (h >> 16)


# ---- the profile lock

class Lock:
    def __init__(self, handle):
        self.handle = handle

    def release(self):
        if self.handle is None:
            return
        if sys.platform == 'win32':
            import ctypes
            ctypes.windll.kernel32.CloseHandle(self.handle)
        else:
            os.close(self.handle)
        self.handle = None

    def __enter__(self):
        return self

    def __exit__(self, *a):
        self.release()


class Busy(Exception):
    """The profile is in use: the game runs, or another companion write holds it."""


def lock(profile):
    """Take the profile lock, as the game does. Lock on success; raises Busy when another process holds it and OSError
    when it cannot be taken at all (no access): a caller that wants to write must stop in both cases."""
    profile = Path(profile)
    if not profile.is_dir():
        raise OSError(f'no profile folder {profile}')
    path = str(profile / LOCK_NAME)
    if sys.platform == 'win32':
        import ctypes
        from ctypes import wintypes
        k32 = ctypes.windll.kernel32
        k32.CreateFileW.restype = wintypes.HANDLE
        k32.CreateFileW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, wintypes.LPVOID, wintypes.DWORD,
                                    wintypes.DWORD, wintypes.HANDLE]

        class OVERLAPPED(ctypes.Structure):
            _fields_ = [('Internal', ctypes.c_void_p), ('InternalHigh', ctypes.c_void_p), ('Offset', wintypes.DWORD),
                        ('OffsetHigh', wintypes.DWORD), ('hEvent', wintypes.HANDLE)]

        k32.LockFileEx.argtypes = [wintypes.HANDLE, wintypes.DWORD, wintypes.DWORD, wintypes.DWORD, wintypes.DWORD,
                                   ctypes.POINTER(OVERLAPPED)]
        # GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE (no delete sharing, as the game), OPEN_ALWAYS
        h = k32.CreateFileW(path, 0xC0000000, 3, None, 4, 0x80, None)
        if h in (None, wintypes.HANDLE(-1).value):
            raise OSError(ctypes.get_last_error() or 'cannot open the profile lock')
        at = OVERLAPPED(Offset=LOCK_OFFSET & 0xffffffff, OffsetHigh=LOCK_OFFSET >> 32)
        if not k32.LockFileEx(h, 3, 0, 1, 0, ctypes.byref(at)):   # EXCLUSIVE | FAIL_IMMEDIATELY
            err = k32.GetLastError()
            k32.CloseHandle(h)
            if err == 33:   # ERROR_LOCK_VIOLATION
                raise Busy(str(profile))
            raise OSError(err, 'cannot lock the profile')
        return Lock(h)
    import errno
    import fcntl
    fd = os.open(path, os.O_RDWR | os.O_CREAT | getattr(os, 'O_CLOEXEC', 0), 0o600)
    try:
        fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except OSError as e:
        os.close(fd)
        if e.errno in (errno.EWOULDBLOCK, errno.EAGAIN):
            raise Busy(str(profile)) from None
        raise
    return Lock(fd)


def in_use(profile):
    """True when the game (or a companion write) holds the profile, False when it is free, None when unknown (no
    profile folder, no access). Takes the lock for a moment only."""
    try:
        with lock(profile):
            return False
    except Busy:
        return True
    except OSError:
        return None


# ---- a consistent copy of the committed save

class Unavailable(Exception):
    pass


def _identity(root):
    """{relative path: (file id, size, mtime)} for every file under root, plus the root folder's own identity."""
    root = Path(root)
    st = os.stat(root)
    ids = {'.': (st.st_ino, st.st_dev, st.st_mtime_ns)}
    for dirpath, dirnames, filenames in os.walk(root):
        dirnames.sort()
        for name in sorted(filenames):
            p = Path(dirpath) / name
            s = os.stat(p)
            ids[p.relative_to(root).as_posix()] = (s.st_ino, s.st_size, s.st_mtime_ns)
    return ids


def _copy_file(src, dst):
    return shutil.copy2(src, dst)


def save_dir(profile, user):
    return Path(profile) / 'save' / user


def progress_only(rel):
    """snapshot's `only` for pages that read slot data alone: slot_*/progress.sav and the slot's small files, not the
    album photos."""
    return rel.startswith('slot_') and not rel.endswith('.jpg')


def _copy_some(src, dest, only):
    for rel in sorted(k for k in _identity(src) if k != '.'):
        if only(rel):
            (dest / rel).parent.mkdir(parents=True, exist_ok=True)
            _copy_file(src / rel, dest / rel)


def snapshot(profile, user, dest, tries=6, wait=0.25, only=None):
    """Copy the committed save of user into dest (created; must not exist) so that it is one whole commit. Retries
    while commits land; Unavailable when it never settles or there is no save. only(relative posix path) limits the
    copy to some files; the identity check still covers the whole save."""
    src = save_dir(profile, user)
    dest = Path(dest)
    for attempt in range(tries):
        if dest.exists():
            shutil.rmtree(dest)
        try:
            before = _identity(src)
            if only:
                dest.mkdir(parents=True)
                _copy_some(src, dest, only)
            else:
                shutil.copytree(src, dest, copy_function=lambda a, b: _copy_file(a, b))
            after = _identity(src)
        except (FileNotFoundError, NotADirectoryError):
            before, after = None, 1   # swapped away mid-copy: try again
        except OSError:
            before, after = None, 2
        if before is not None and before == after:
            return dest
        time.sleep(wait * (attempt + 1))
    if dest.exists():
        shutil.rmtree(dest, ignore_errors=True)
    raise Unavailable(f'the save of {user} kept changing or is missing')


# ---- progress.sav

class Progress:
    def __init__(self, data):
        self.data = bytes(data)
        if len(self.data) < 0x20:
            raise ValueError('too short for a game save')
        self.magic, self.version, self.data_offset = struct.unpack_from('<III', self.data, 0)
        if self.magic != MAGIC:
            raise ValueError('not a game save (wrong magic)')
        self.layout = LAYOUTS.get(self.version)
        self.index = {}      # hash -> (section name, entry offset)
        self.counts = {}
        if not self.layout:
            return
        if not (0x20 < self.data_offset <= len(self.data)) or (self.data_offset - 0x20) % 8:
            raise ValueError('damaged save header')
        sec = -1
        for off in range(0x20, self.data_offset, 8):
            h = struct.unpack_from('<I', self.data, off)[0]
            if h == 0:
                sec += 1
                if sec >= len(SECTIONS):
                    raise ValueError('more type sections than the known layout has')
                self.counts[SECTIONS[sec]] = 0
                continue
            if sec < 0:
                raise ValueError('entries before the first section')
            name = SECTIONS[sec]
            self.counts[name] += 1
            self.index[h] = (name, off)

    @property
    def known(self):
        return self.layout is not None

    def get(self, key):
        """The inline value of key (int, uint, bool, float, enum) or None when absent or not inline."""
        h = key if isinstance(key, int) else murmur3(key)
        if h not in self.index:
            return None
        sec, off = self.index[h]
        if sec not in INLINE:
            return None
        if sec == 'int':
            return struct.unpack_from('<i', self.data, off + 4)[0]
        if sec == 'float':
            return struct.unpack_from('<f', self.data, off + 4)[0]
        if sec == 'bool':
            return bool(struct.unpack_from('<I', self.data, off + 4)[0])
        return struct.unpack_from('<I', self.data, off + 4)[0]


def read_progress(path):
    return Progress(Path(path).read_bytes())


def picture(slot_dir):
    """The small picture the game keeps of the moment a slot was saved: the JPEG inside caption.sav, its length in the
    four bytes before it. None without one, or while the game swaps the save."""
    try:
        with open(Path(slot_dir) / 'caption.sav', 'rb') as f:
            data = f.read(MAX_CAPTION)
    except OSError:
        return None
    at = data.find(b'\xff\xd8\xff')
    if at < 4:
        return None
    jpeg = data[at:at + struct.unpack_from('<I', data, at - 4)[0]]
    return jpeg if jpeg.endswith(b'\xff\xd9') else None


def last_slot(profile):
    """(slot folder, time saved) of the newest slot of the user who plays the profile; (None, None) without a save."""
    users = users_of(profile)
    slots = []
    for progress in (save_dir(profile, users[0]).glob('slot_*/progress.sav') if users else ()):
        try:
            slots.append((progress.stat().st_mtime, progress.parent))
        except OSError:
            pass   # swapped away by a save that lands now
    if not slots:
        return None, None
    saved, slot = max(slots)
    return slot, int(saved)


def users_of(profile):
    """The users with saves in a profile, the one who plays first."""
    from . import profiles
    active = profiles.active_user(profile)
    return sorted(profiles.users_in(profile), key=lambda u: u != active)


def slot_summary(slot_dir):
    p = Path(slot_dir) / 'progress.sav'
    out = {'slot': Path(slot_dir).name}
    try:
        st = p.stat()
        out.update(size=st.st_size, modified=int(st.st_mtime), picture=picture(slot_dir) is not None)
        prog = read_progress(p)
        out.update(layout=prog.layout, version=f'{prog.version:#x}', known=prog.known)
        if prog.known:
            from . import editor, manager
            try:
                editor.field(prog)
                out['edit_digest'] = hashlib.sha256(prog.data).hexdigest()
            except manager.Refused as e:
                out['read_only'] = str(e)
            out.update(rupees=prog.get('PlayerStatus.CurrentRupee'), hearts=prog.get('PlayerStatus.MaxLife'),
                       keys=len(prog.index))
    except (OSError, ValueError) as e:
        out['error'] = str(e)
    return out


def save_summary(root):
    root = Path(root)
    return [slot_summary(d) for d in sorted(root.glob('slot_*')) if (d / 'progress.sav').is_file()]


# ---- the backup store (runtime/fs_host.c "save backup store")

REASONS = ('commit', 'boot', 'manual', 'pre-edit', 'pre-import', 'pre-restore', 'pre-update')


def parse_backup_name(name):
    """(reason, sortable stamp) for a store folder name YYYYMMDD-HHMMSS-mmm[-NNN][-<reason>], legacy names without a
    reason being commits; None for any other folder (player-named copies and the like)."""
    if len(name) < 19 or name[8] != '-' or name[15] != '-':
        return None
    if not (name[:8].isdigit() and name[9:15].isdigit() and name[16:19].isdigit()):
        return None
    rest = name[19:]
    if not rest:
        return 'commit', name
    if rest[0] != '-':
        return None
    parts = rest[1:].split('-', 1)
    if parts[0].isdigit():
        rest = parts[1] if len(parts) > 1 else ''
    else:
        rest = rest[1:]
    reason = rest or 'commit'
    return (reason, name) if reason in REASONS else None


def backups(profile):
    """The store's snapshots, newest first: name, reason, created, game version, user, hash, files, size, and the
    player's label (label.txt, written by the save manager)."""
    root = Path(profile) / 'save-backup'
    out = []
    try:
        entries = list(root.iterdir())
    except OSError:
        return out
    for d in entries:
        parsed = parse_backup_name(d.name) if d.is_dir() else None
        if not parsed:
            continue
        from . import paths
        m = paths.read_json(d / 'manifest.json') or {}
        try:
            label = (d / 'label.txt').read_text(encoding='utf-8').strip()[:80]
        except OSError:
            label = ''
        out.append({'name': d.name, 'reason': m.get('reason', parsed[0]), 'created': m.get('created_utc'),
                    'game_version': m.get('game_version'), 'user': m.get('user'), 'hash': m.get('hash'),
                    'files': m.get('files'), 'size': m.get('size'), 'label': label,
                    'complete': bool(m.get('hash'))})
    out.sort(key=lambda e: e['name'], reverse=True)
    return out


def tree_hash(root):
    """runtime/fs_host.c hash_tree: SHA-256 over sorted relative paths and contents, the root manifest.json and
    label.txt left out, so a companion copy and the game's own snapshot of one save hash alike."""
    s = hashlib.sha256()
    files = size = 0

    def walk(d, rel):
        nonlocal files, size
        for e in sorted(os.scandir(d), key=lambda e: e.name.encode()):
            if e.is_symlink():
                continue
            sub = f'{rel}/{e.name}' if rel else e.name
            if not rel and e.name in ('manifest.json', 'label.txt'):
                continue
            if e.is_dir():
                walk(e.path, sub)
            else:
                data = Path(e.path).read_bytes()
                s.update(b'F\0' + sub.encode() + b'\0' + len(data).to_bytes(8, 'little'))
                s.update(data)
                files += 1
                size += len(data)

    walk(Path(root), '')
    return s.hexdigest(), files, size


def temp_dir(state):
    base = Path(state) / 'tmp'
    base.mkdir(parents=True, exist_ok=True)
    return Path(tempfile.mkdtemp(dir=base))
