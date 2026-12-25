"""The lift cache: which chunks of an earlier run can stay as they are.

The C of a chunk follows from the generator, the module and its function starts, the functions of the chunk, and what the patch
table has at their addresses. A key is a hash of all that. <module>/lift_cache.json has the key of each chunk, what the
manifest and folded.txt need of it, and the size, time and hash of its file. A chunk with the same key and an untouched file
is not lifted again, so after a change to one cheat only the chunks with its sites are.
"""
import bisect
import hashlib
import json
import os
import sys
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass, field
from pathlib import Path

from check_content import GENERATED_MARKER

HERE = Path(__file__).resolve().parent
FILE = 'lift_cache.json'
VERSION = 1   # of the file's format
KEPT = 'functions', 'bytes', 'stats', 'unsupported', 'folded', 'sha256', 'size', 'mtime_ns'   # of a Result, in the file


@dataclass
class Result:
    """What is known about a chunk after the lift, or from the cache."""
    module: str
    number: int
    file: str                  # its name
    key: str
    functions: int
    bytes: int                 # of C
    stats: dict                # recomp/emit.py Emitter.stats
    unsupported: dict          # {why an instruction has no C: how many}
    folded: list = field(default_factory=list)   # [[start, end]] of the bytes the jump tables read
    sha256: str = ''           # of the file, and its size and time; None if it could not be written
    size: int | None = None
    mtime_ns: int | None = None
    written: bool = False      # it has other C than before
    reused: bool = False
    error: str | None = None   # why it could not be written
    seconds: float = 0.0


def digest(data):
    return hashlib.sha256(data).hexdigest()


def _key(*parts):
    """A hash of numbers, strings, and lists and dicts of them."""
    return digest(json.dumps(parts, separators=(',', ':')).encode())


# ---------------------------------------------------------------- keys

def generator_key(options):
    """The generator: its sources, the marker in the header, the Python that runs it, and the options of the Emitter."""
    sources = [(path.name, digest(path.read_bytes())) for path in sorted(HERE.glob('*.py'))]
    return _key('generator', VERSION, sys.version_info[:2], GENERATED_MARKER, sorted(options.items()), sources)


def module_key(generator, name, path, base, starts, plugin=None):
    """The module: its file, base and function starts, which decide what a branch becomes. plugin: what the patch table says
    about a plugin (Table.plugin_inputs, first its image, which is hashed too)."""
    image = plugin and digest(Path(plugin[0]).read_bytes())
    return _key(generator, name, digest(Path(path).read_bytes()), base, digest(starts.tobytes()), plugin, image)


class ChunkKeys:
    """The keys of a module's chunks. inputs: what its Emitter gets beside the module and the options. Whatever has
    addresses, a dict or a set, counts for the chunk they are in, and anything else for all. So no input can be missing in
    the key, but what an Emitter does with an address must only change the C of the function that is there."""

    def __init__(self, module, inputs):
        self.module, self.common, self.at = module, [], []
        for name, value in sorted(inputs.items()):
            if isinstance(value, (dict, set, frozenset)):
                self.at.append((name, sorted(value), value))
                self.common.append((name, 'by address'))   # an empty set is not the same as None
            else:
                self.common.append((name, value))

    def key(self, number, functions):
        """Of chunk number, which has the functions [(entry, end)]."""
        lo, hi = functions[0][0], functions[-1][1]
        here = []
        for name, addresses, value in self.at:
            addresses = addresses[bisect.bisect_left(addresses, lo):bisect.bisect_left(addresses, hi)]
            here.append((name, [(a, value[a]) for a in addresses] if isinstance(value, dict) else addresses))
        return _key(self.module, number, functions, self.common, here)


# ---------------------------------------------------------------- the file

def _check(file, entry):
    """The digest of an entry. Its values go into the manifest and folded.txt unseen, so one that was changed in the file
    must not count: folded.txt keeps the data writes of mods off those bytes."""
    return _key(file, entry['key'], [entry[k] for k in KEPT])


def text(name, results):
    """The file for the chunks of module name. One that could not be written is not in it."""
    chunks = {}
    for r in results:
        if r.error is None and r.size is not None:
            entry = {'key': r.key, **{k: getattr(r, k) for k in KEPT}}
            chunks[r.file] = {**entry, 'check': _check(r.file, entry)}
    return json.dumps({'module': name, 'marker': GENERATED_MARKER, 'version': VERSION, 'chunks': chunks},
                      separators=(',', ':')) + '\n'


def load(folder):
    """{chunk file: entry} of the file in folder, without entries that are damaged; {} if there is no file to use."""
    try:
        cache = json.loads((folder / FILE).read_text())
        chunks = cache['chunks'].items() if cache['version'] == VERSION else ()
    except (OSError, ValueError, KeyError, TypeError, AttributeError):
        return {}
    good = {}
    for file, entry in chunks:
        try:
            if entry['check'] == _check(file, entry):
                good[file] = entry
        except (KeyError, TypeError):
            pass
    return good


def _untouched(path, entry):
    """The file is the one the entry is about. The hash is for damage that leaves size and time alone, which would
    otherwise stay for good."""
    try:
        now = path.stat()
        return (now.st_size, now.st_mtime_ns) == (entry['size'], entry['mtime_ns']) and digest(path.read_bytes()) == entry['sha256']
    except OSError:
        return False


def reusable(tasks):
    """The Results of the tasks (recomp/workers.py Task) that need no lift. Threads hash the files, about 1 GB."""
    caches = {folder: load(folder) for folder in {Path(task.path).parent for task in tasks}}
    found = []
    for task in tasks:
        path = Path(task.path)
        entry = caches[path.parent].get(path.name)
        if entry and entry['key'] == task.key:
            found.append((task, path, entry))
    with ThreadPoolExecutor(min(16, os.cpu_count() or 4)) as threads:
        untouched = list(threads.map(lambda f: _untouched(*f[1:]), found))
    return [Result(task.module, task.number, path.name, task.key, reused=True, **{k: entry[k] for k in KEPT})
            for (task, path, entry), good in zip(found, untouched) if good]
