"""What is known about compiled files: whether one still is what the compiler wrote, and whether another build's can stand in for one.

obj/objects.sha256, a line for each object: its hash, size, time and path. An object is compiled again only when what it is made of
changes, so one that a bad disk or memory changed would stay for good. Before every link each is therefore hashed; one with the
recorded size and time but another hash is deleted and compiled again.

obj/recipes.json, of a build that others may take objects from: what each object of the generated C was made of. A build in another
folder (--out) links to an object of build/<version> when its own recipe for it is the same: the compiler, the flags, and the contents
of every file the compile read, by their place below runtime/ and the generated C. So a private lift that changes one function
compiles one or two files of 400.

Standard library only.
"""
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess

HASHES, RECIPES, TAKEN = 'objects.sha256', 'recipes.json', 'reused.txt'
# With these clang looks for headers in more places, or takes more options
CLANG_VARIABLES = ('CPATH', 'C_INCLUDE_PATH', 'CPLUS_INCLUDE_PATH', 'OBJC_INCLUDE_PATH', 'CCC_OVERRIDE_OPTIONS')


def file_sha256(path):
    with open(path, 'rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def write_if_changed(path, text):
    """An unchanged file keeps its time, so that Ninja builds nothing from it again."""
    if path.is_file() and path.read_text(encoding='utf-8', errors='replace') == text:
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding='utf-8', newline='\n')


class Hashes:
    def __init__(self, out):
        self.folder, self.known = out / 'obj', {}
        if (self.folder / HASHES).is_file():
            for line in (self.folder / HASHES).read_text(encoding='utf-8').splitlines():
                sha, size, time, name = line.split(' ', 3)
                self.known[name] = (sha, int(size), int(time))

    def spoiled(self, objects):
        """The objects that are no longer what they were. New ones are recorded."""
        def look(o):
            st = o.stat()
            return o, (file_sha256(o), st.st_size, st.st_mtime_ns)
        bad = []
        with ThreadPoolExecutor(8) as pool:
            for o, now in pool.map(look, objects):
                name = o.relative_to(self.folder).as_posix()
                was = self.known.get(name)
                if was and was[1:] == now[1:] and was[0] != now[0]:
                    bad.append(o)
                else:
                    self.known[name] = now
        return bad

    def save(self):
        write_if_changed(self.folder / HASHES, ''.join(f'{sha} {size} {time} {name}\n' for name, (sha, size, time) in sorted(self.known.items())))


class Recipes:
    """runtime, gen: the folders of this build."""

    def __init__(self, kit, runtime, gen):
        self.kit, self.roots, self.hashes = kit, {'runtime': runtime.resolve(), 'gen': gen.resolve()}, {}
        clang = kit.clang.resolve()
        parts = [clang, *(p for d in (clang.parent, clang.parent.parent / 'lib') for name in ('libclang-cpp*', 'libLLVM*') for p in sorted(d.glob(name)) if p.is_file())]
        self.compiler = [*((p.name, file_sha256(p)) for p in parts), *(f'{v}={os.environ[v]}' for v in CLANG_VARIABLES if os.environ.get(v))]

    def role(self, p):
        for name, root in self.roots.items():
            if p.is_relative_to(root):
                return f'{name}:{p.relative_to(root).as_posix()}'
        return p.as_posix()

    def file(self, role):
        name, _, rest = role.partition(':')
        return self.roots[name] / rest if name in self.roots else Path(role)

    def _contents(self, role):
        """The file's hash, and in which of our folders one of its name lies: a new one could be found first."""
        if role not in self.hashes:
            p = self.file(role)
            near = [r for r, root in self.roots.items() if (root / p.name).is_file()] if role != p.as_posix() else []
            self.hashes[role] = (file_sha256(p), near) if p.is_file() else None
        return self.hashes[role]

    def recipe(self, roles, slow):
        """What an object is made of, as one hash. A file that is not there counts as one with other contents."""
        read = [(r, self._contents(r)) for r in sorted(roles)]
        profile = file_sha256(self.kit.profile) if self.kit.profile and slow is not None else None
        return hashlib.sha256(json.dumps([self.compiler, [f for f in self.kit.gen if not f.startswith('-fprofile-use=')], profile, bool(slow), read]).encode()).hexdigest()


def read_by_compiler(ninja, build_ninja, folder, env):
    """{object: [files its compile read]} from Ninja's records, whole paths."""
    said = subprocess.run([ninja, '-f', build_ninja, '-t', 'deps'], cwd=folder, env=env, capture_output=True, text=True)
    deps, files = {}, None
    for line in said.stdout.splitlines():
        if line.startswith(' '):
            files.append((folder / line.strip()).resolve())
        elif ': #deps ' in line:
            files = deps[(folder / line.split(': #deps ')[0]).resolve()] = []
            if not line.endswith('(VALID)'):
                files.append(folder / 'nothing')        # which is not there: no recipe
    return deps


def record(out, recipes, objects, deps):
    """Write the recipes of objects, {object: whether its file is compiled for speed}. An object that is older than something it was
    made of has none: that was changed while it was compiled."""
    lines = {}
    for o, slow in objects.items():
        files = deps.get(o.resolve())
        if not files or not all(f.is_file() for f in files):
            continue
        made = o.stat().st_mtime_ns
        if all(f.stat().st_mtime_ns <= made for f in files):
            roles = sorted({recipes.role(f) for f in files})
            lines[o.relative_to(out / 'obj').as_posix()] = [recipes.recipe(roles, slow), roles]
    write_if_changed(out / 'obj' / RECIPES, json.dumps(lines))


def take(out, giver, make_recipes, objects):
    """Link to the objects of the build in giver that ours would equal. Returns ({object}, {object: why not})."""
    table = giver / 'obj' / RECIPES
    if not table.is_file():
        return set(), dict.fromkeys(objects, f'{giver.name} has no recipes yet: build it once')
    taken, why = set(), {}
    given, known, recipes = json.loads(table.read_text(encoding='utf-8')), Hashes(giver).known, make_recipes()
    for o, slow in objects.items():
        name = o.relative_to(out / 'obj').as_posix()
        theirs = giver / 'obj' / name
        if name not in given:
            why[o] = 'no recipe'
        elif recipes.recipe(given[name][1], slow) != given[name][0]:
            why[o] = 'made of something else'
        elif not theirs.is_file() or name not in known or file_sha256(theirs) != known[name][0]:
            why[o] = 'the object is not what it was'
        else:
            taken.add(o)
            if o.is_file() and os.path.samefile(o, theirs):
                continue
            o.parent.mkdir(parents=True, exist_ok=True)
            o.unlink(missing_ok=True)
            try:
                os.link(theirs, o)
            except OSError:         # another drive
                shutil.copy2(theirs, o)
    return taken, why


def give_back(out, taken):
    """Delete what was another build's and is not now, or Ninja might take it for ours. Returns the file that says which are: the
    link depends on it, because an object from elsewhere can be older than the game it goes into."""
    table = out / 'obj' / TAKEN
    before = [line.split(' ')[-1] for line in table.read_text(encoding='utf-8').splitlines()] if table.is_file() else []
    now = {o.relative_to(out).as_posix(): o for o in taken}
    for name in before:
        if name not in now:
            (out / name).unlink(missing_ok=True)
    if before or now:
        write_if_changed(table, ''.join(f'{file_sha256(o)} {name}\n' for name, o in sorted(now.items())))
    return table if now else None
