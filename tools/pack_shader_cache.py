"""Joins the files of a shader cache into one, shader-cache.pack, and deletes them.

    python tools\\pack_shader_cache.py <install folder>\\shader-cache [--keep] [--read-workers N]

A translated shader is four small files, an install has over 100,000 of them, and everything that walks through a
folder, from backups to virus scanners, suffers. The game (runtime/gfx_shader.c, "cache pack") looks into the pack
first and writes new translations as files again, so this can run any time the game is closed: it adds what is new. A
file replaces the entry of the same name.

The pack, little-endian: b'TKSPACK1', u32 count, u32 0, then per entry, sorted by kind and name, the 32 bytes the file
name spells in hex, u32 kind, u32 size, u64 offset. The contents follow.
"""
import argparse
import os
import re
import struct
import sys
import time
from collections import deque
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import hostmem

PACK = 'shader-cache.pack'
MAGIC = b'TKSPACK1'
HEAD, ENTRY = struct.Struct('<8sII'), struct.Struct('<32sIIQ')
MAX_ENTRIES = 1 << 24   # the game refuses more
KINDS = {'.spv': 1, '.res.json': 2, '.use': 3, '.in': 4}
USE_KIND, INPUT_KIND = KINDS['.use'], KINDS['.in']
USE_SIZE = 20
FILE_NAME = re.compile(r'([0-9a-f]{64})(\.spv|\.res\.json|\.use|\.in)')

MAX_READERS = 8
AHEAD_BYTES = 32 << 20      # read and not yet written, at most
LOW_FREE_RAM = 512 << 20    # with less the machine is swapping already, and more reading at once makes it worse
REPORT_EVERY = 128          # files


def is_whole(kind, data):
    """Whether a file has contents the game would take; one it was stopped while writing does not."""
    return len(data) == USE_SIZE if kind == USE_KIND else bool(data)


def loose_files(cache):
    """{(kind, name): (path, size)}. The inputs have a folder of their own, in/."""
    found = {}
    for folder, holds_inputs in ((cache, False), (cache / 'in', True)):
        if not folder.is_dir():
            continue
        with os.scandir(folder) as entries:
            for entry in entries:
                name = FILE_NAME.fullmatch(entry.name)
                if name and (KINDS[name[2]] == INPUT_KIND) == holds_inputs and entry.is_file():
                    found[KINDS[name[2]], bytes.fromhex(name[1])] = Path(entry.path), entry.stat().st_size
    return found


def read_pack(path):
    """{(kind, name): (offset, size)}: the usable entries of a pack. Without one, or with a damaged one, none."""
    try:
        f = open(path, 'rb')
    except FileNotFoundError:
        return {}
    with f:
        size = os.fstat(f.fileno()).st_size
        head = f.read(HEAD.size)
        magic, count, _ = HEAD.unpack(head) if len(head) == HEAD.size else (b'', 0, 0)
        # The count decides how much is read next, so it has to be possible before it is believed.
        fits = magic == MAGIC and count <= MAX_ENTRIES and HEAD.size + count * ENTRY.size <= size
        index = f.read(count * ENTRY.size) if fits else b''
    if not fits or len(index) != count * ENTRY.size:
        print(f'{path}: damaged, made anew from the files', flush=True)
        return {}
    return {(kind, name): (offset, length) for name, kind, length, offset in ENTRY.iter_unpack(index)
            if offset + length <= size}


# ---- reading many small files

def read_workers(cpus, free):
    """How many files to read at a time. The time goes into opening them and into the virus scanner, which has threads
    of its own, so half the processors are enough. `free`: free memory in bytes, None when unknown."""
    if free is not None and free < LOW_FREE_RAM:
        return 1
    return max(1, min(MAX_READERS, (cpus or 1) // 2))


def machine_read_workers():
    """read_workers for this machine, and why."""
    cpus = os.cpu_count()
    try:
        free = hostmem.available_ram()
    except (OSError, AttributeError, ValueError):
        free = None
    workers = read_workers(cpus, free)
    memory = 'free memory unknown' if free is None else f'{free / 2**20:.0f} MiB free memory'
    return workers, f'{workers} at a time ({cpus} CPUs, {memory})'


def read_loose(path):
    try:
        return path.read_bytes()
    except OSError:
        return None


class ReadAhead:
    """Reads files on threads a little ahead of whoever writes them. contents() gives them in order, exactly as reading
    them one by one would. When a thread cannot start or runs out of memory, the caller reads that file itself: a slow
    pack is better than none."""

    def __init__(self, files, workers, max_bytes=AHEAD_BYTES):
        self.files, self.max_bytes = iter(files), max_bytes   # (key, path, size)
        self.max_files = 2 * workers
        self.pool = ThreadPoolExecutor(workers) if workers > 1 else None
        self.waiting = deque()   # (key, path, size, future or None)
        self.bytes = 0
        self.next = next(self.files, None)

    def _start(self, path):
        if self.pool:
            try:
                return self.pool.submit(read_loose, path)
            except (RuntimeError, MemoryError) as error:
                self._give_up(error)
        return None

    def _give_up(self, error):
        print(f'pack-cache: reading ahead failed ({type(error).__name__}: {error}); going on file by file', flush=True)
        self.pool, pool = None, self.pool
        if pool:
            pool.shutdown(wait=False, cancel_futures=True)

    def _fill(self):
        """Starts reads up to both limits. One file is always allowed, however large."""
        while self.next and len(self.waiting) < self.max_files:
            key, path, size = self.next
            if self.waiting and self.bytes + size > self.max_bytes:
                return
            self.waiting.append((key, path, size, self._start(path)))
            self.bytes += size
            self.next = next(self.files, None)

    def contents(self):
        try:
            while True:
                self._fill()
                if not self.waiting:
                    return
                key, path, size, future = self.waiting.popleft()
                try:
                    data = future.result() if future and not future.cancelled() else read_loose(path)
                except Exception as error:   # noqa: BLE001  whatever a thread died of, the file may still be readable
                    self._give_up(error)
                    data = read_loose(path)
                yield key, data
                self.bytes -= size
        finally:
            if self.pool:
                self.pool.shutdown(cancel_futures=True)


# ---- the pack

def write_pack(out_path, old_path, keys, old, loose, workers, report):
    """Writes the pack of all keys: the loose file when it is whole, else the entry of the old pack, else nothing.
    Returns (index, paths of the files that went in, size)."""
    index, added = [], []
    with open(out_path, 'wb') as out, open(old_path if old else os.devnull, 'rb') as packed:
        # The index comes first and its offsets last: leave room for every name, also for those that drop out.
        out.seek(HEAD.size + len(keys) * ENTRY.size)
        fresh = ReadAhead(((key, *loose[key]) for key in keys if key in loose), workers).contents()
        for done, key in enumerate(keys, 1):
            data = next(fresh)[1] if key in loose else None
            if data is not None and is_whole(key[0], data):
                added.append(loose[key][0])
            elif key in old:
                offset, size = old[key]
                packed.seek(offset)
                data = packed.read(size)
            else:
                data = b''
            if is_whole(key[0], data):
                index.append(ENTRY.pack(key[1], key[0], len(data), out.tell()))
                out.write(data)
            report('read', done, len(keys))
        size = out.tell()
        out.seek(0)
        out.write(HEAD.pack(MAGIC, len(index), 0) + b''.join(index))
        out.flush()
        os.fsync(out.fileno())   # the files go next, so the pack has to be on the disk
    return index, added, size


def pack(cache, keep=False, read_workers=None, progress=None):
    """Puts the loose files of a cache into its pack. Returns (entries, files added, names left out, size).
    progress(phase, done, total) is called now and then."""
    workers = read_workers or machine_read_workers()[0]
    cache = Path(cache)
    target, unfinished = cache / PACK, cache / (PACK + '.tmp')
    old, loose = read_pack(target), loose_files(cache)
    if not loose:   # nothing new: leave a gigabyte alone
        return len(old), 0, 0, target.stat().st_size if target.is_file() else 0

    def report(phase, done, total):
        if progress and (done % REPORT_EVERY == 0 or done == total):
            progress(phase, done, total)

    keys = sorted(old.keys() | loose.keys())
    try:
        index, added, size = write_pack(unfinished, target, keys, old, loose, workers, report)
        os.replace(unfinished, target)
    finally:
        unfinished.unlink(missing_ok=True)   # after an error: up to a gigabyte of no use

    if not keep:
        for done, path in enumerate(added, 1):
            path.unlink(missing_ok=True)
            report('cleanup', done, len(added))
        try:
            (cache / 'in').rmdir()
        except OSError:
            pass   # something else is in there
    return len(index), len(added), len(keys) - len(index), size


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('cache', type=Path, help='the shader-cache folder next to the game')
    ap.add_argument('--keep', action='store_true', help='leave the files where they are')
    ap.add_argument('--read-workers', type=int, choices=range(1, 17), metavar='1..16',
                    help='files to read at a time (default: by processors and free memory)')
    a = ap.parse_args()
    if not a.cache.is_dir():
        sys.exit(f'{a.cache} is not a folder')
    workers, why = (a.read_workers, f'{a.read_workers} at a time') if a.read_workers else machine_read_workers()
    print(f'pack-cache: reading {why}', flush=True)
    shown = 0.0

    def progress(phase, done, total):
        nonlocal shown
        if done == total or time.monotonic() - shown >= 5:
            shown = time.monotonic()
            print(f'pack-cache: {phase}: {done} of {total} files', flush=True)

    entries, added, left_out, size = pack(a.cache, a.keep, workers, progress)
    print(f'{a.cache / PACK}: {entries} entries, {size / 2**20:.0f} MiB, {added} files added'
          + (f', {left_out} unreadable or empty left out' if left_out else ''), flush=True)


if __name__ == '__main__':
    main()
