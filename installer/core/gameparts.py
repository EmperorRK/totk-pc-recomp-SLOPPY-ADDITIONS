"""The parts of a game folder that come straight out of the player's files: the game's code and its data."""
import hashlib
import os
import shutil
from pathlib import Path

from .engine import Failed, Part, read_json, replace, write_json
from .find import expected
from .gamefiles import Keys, Merged, Package, Trouble, code_files, files_of

SPARE = 256 << 20       # left free beside the game data


def stamp(path):
    """A file as it is now, without reading it."""
    info = os.stat(path)
    return [str(path), info.st_size, info.st_mtime_ns]


class _FromGame(Part):
    def __init__(self, source):
        """source: find.find()'s answer with base, update, keys and version set."""
        self.source, self.expected = source, expected(source['version'])

    def key(self):
        # What comes out is known beforehand, so a moved or renamed dump makes no difference
        return self.wanted()

    def make(self, job):
        if self.good(job):          # from an earlier Setup, or a record that was lost
            job.log('kept what is there')
            return
        if not self.source.get('keys'):
            raise Failed('files_needed')        # a rebuild has only what is in the folder
        try:
            keys = Keys(self.source['keys'])
            here = job.folder / 'build-cache'       # a compressed file may need room to unpack: on the game's own disk
            here.mkdir(parents=True, exist_ok=True)
            with Package(self.source['base'], keys, here) as base, Package(self.source['update'], keys, here) as update:
                self.take(job, base, update)
        except Trouble as error:
            raise Failed(error.reason, error.detail) from error


class Code(_FromGame):
    name, outputs = 'code-files', ('exefs/main', 'exefs/main.npdm', 'exefs/rtld', 'exefs/sdk', 'exefs/subsdk0')

    def wanted(self):
        return self.expected['exefs_sha256']

    def good(self, job):
        folder = job.folder / 'exefs'
        try:
            return all(name == 'main.npdm' or hashlib.sha256((folder / name).read_bytes()).hexdigest() == digest
                       for name, digest in self.wanted().items()) and (folder / 'main.npdm').is_file()
        except OSError:
            return False

    def take(self, job, base, update):
        files, want = dict(code_files(update.program())), self.wanted()
        for name, digest in want.items():
            if name not in files:
                raise Failed('damaged', name)
            # The npdm holds the maker's signature and differs between equally good dumps
            if name != 'main.npdm' and hashlib.sha256(files[name]).hexdigest() != digest:
                raise Failed('other_version', name)
        folder = job.folder / 'exefs'
        folder.mkdir(parents=True, exist_ok=True)
        for name in want:
            new = folder / (name + '.new')
            new.write_bytes(files[name])
            replace(new, folder / name)


class Data(_FromGame):
    name, outputs, heavy = 'data', ('romfs/romfs.bin', 'romfs/index.json'), True

    def wanted(self):
        return self.expected['romfs']

    def good(self, job):
        image, want, done, digest = job.folder / 'romfs/romfs.bin', self.wanted(), 0, hashlib.sha256()
        if not data_there(job.folder, self.source['version']):
            return False
        with open(image, 'rb', buffering=0) as f:
            while block := f.read(8 << 20):
                digest.update(block)
                done += len(block)
                job.progress(done, want['size'], 'bytes')
        if digest.hexdigest() != want['sha256']:
            return False
        if read_json(job.folder / 'romfs/index.json').get('romfs_sha256') != want['sha256']:
            write_json(job.folder / 'romfs/index.json', index_of(image, want))
        return True

    def take(self, job, base, update):
        merged, want = Merged(base.program(), update.program()), self.wanted()
        if merged.size != want['size']:
            raise Failed('other_version', 'game data')
        folder = job.folder / 'romfs'
        folder.mkdir(parents=True, exist_ok=True)
        new = folder / 'romfs.bin.new'
        new.unlink(missing_ok=True)
        old = folder / 'romfs.bin'
        unpacked = sum(archive.length for archive in (base.program(), update.program())
                       if archive.packed and archive.packed.stream)
        need = merged.size + unpacked + SPARE
        if shutil.disk_usage(folder).free < need:
            # Another version's data is of no use to the new one: its place is enough
            if not old.exists() or shutil.disk_usage(folder).free + old.stat().st_size < need:
                raise Failed('disk_full', f'{need / 1e9:.0f} GB')
            old.unlink()
        digest = hashlib.sha256()
        try:
            with open(new, 'wb') as f:
                for block in merged.data(lambda now, total: job.progress(now, total, 'bytes')):
                    f.write(block)
                    digest.update(block)
                f.flush()
                os.fsync(f.fileno())
            if digest.hexdigest() != want['sha256']:
                raise Failed('other_version', 'game data')
            index = index_of(new, want)
            replace(new, old)
        finally:
            new.unlink(missing_ok=True)
        write_json(folder / 'index.json', index)


def data_there(folder, version):
    """Whether the game data has the right size, without reading it."""
    try:
        return (Path(folder) / 'romfs/romfs.bin').stat().st_size == expected(version)['romfs']['size']
    except OSError:
        return False


def index_of(image, want):
    """romfs/index.json: where each file lies in romfs.bin. The game's build and the Companion read it."""
    with open(image, 'rb') as f:
        def read(at, size):
            f.seek(at)
            return f.read(size)
        files = files_of(read, Path(image).stat().st_size)
    return {'status': 'pass', 'romfs_size': want['size'], 'romfs_sha256': want['sha256'],
            'files': [{'path': path, 'offset': at, 'size': size} for path, (at, size) in sorted(files.items())]}
