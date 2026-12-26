"""What tools/make_release.py and tools/make_release_linux.py have in common.

    Downloads   pinned files, kept and unpacked under toolchain/
    Package     a release folder on one system: where its programs are, and the steps that are the same on both

Nothing here knows what goes into the folder; that is in the two scripts.
"""
from __future__ import annotations

import hashlib
import os
import re
import shutil
import subprocess
import sys
import tarfile
import time
import urllib.error
import urllib.request
import zipfile
from dataclasses import dataclass, field
from pathlib import Path

import build_game
import check_content
import runtime_abi

ROOT = Path(__file__).resolve().parents[1]
MAIN_ROOT = (ROOT / 'build').resolve().parent   # a worktree has build/ as a link to the one of the main checkout
RUNTIME_LIBS = {'v3': 'libtotkrt.a', 'v2': 'libtotkrt-v2.a'}
PROBES = '--probe-kernel', '--probe-vkexec', '--probe-nvn-tex', '--probe-shader'

# Run by the package's own Python: is all there that an installation needs?
LAYOUT_CHECK = '''
import sys
from pathlib import Path
from installer.layout import release_layout
layout = release_layout(Path(sys.argv[1]))
missing = {cpu: layout.missing(cpu) for cpu in ("v3", "v2")}
print("layout:", layout.release, *(f"missing_{cpu}: {files}" for cpu, files in missing.items()))
sys.exit(any(missing.values()))
'''


def run(command, **options):
    words = [str(word) for word in command]
    print('+', *words, flush=True)
    return subprocess.run(words, check=True, **options)


def last_line(done):
    """Of what a program said: its output, or else its errors."""
    return next((text.strip().splitlines()[-1] for text in (done.stdout, done.stderr) if text and text.strip()), '')


def mib(size):
    return f'{size / 2 ** 20:.1f} MiB'


def dir_size(folder):
    return sum(file.stat().st_size for file in Path(folder).rglob('*') if file.is_file())


def starts_with(file, magic):
    with open(file, 'rb') as f:
        return f.read(len(magic)) == magic


def sha256_file(path):
    with open(path, 'rb') as file:
        return hashlib.file_digest(file, 'sha256').hexdigest()


def copy_files(pairs, folder):
    """pairs: (file, its name in folder)."""
    folder.mkdir(parents=True, exist_ok=True)
    for source, name in pairs:
        shutil.copy2(source, folder / name)


def copy_tree(source, target, skip=lambda name: False):
    """The files of source but those for which skip(path with /) holds. No empty folders."""
    for file in sorted(source.rglob('*')):
        name = file.relative_to(source)
        if file.is_file() and not skip(name.as_posix()):
            (target / name).parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(file, target / name)


def lifted_version():
    """The game version whose generated code a build here can use."""
    for tag in 'v121', 'v143':
        if (MAIN_ROOT / 'generated' / tag / 'layout.json').is_file():
            return tag
    sys.exit('neither generated/v121 nor generated/v143 exists; extract and lift one game version first')


class Downloads:
    """Files by name: pins has (address, SHA-256) for each. One whose content is not that never gets used."""

    def __init__(self, pins, folder, unpacked, names=()):
        self.pins, self.folder, self.unpacked, self.names = pins, folder, unpacked, dict(names)

    def fetch(self, name):
        """The local copy. An interrupted download goes on where it stopped."""
        address, wanted = self.pins[name]
        file = self.folder / (self.names.get(name) or address.split('?')[0].rsplit('/', 1)[1].replace('%7E', '~'))
        if file.is_file():
            if sha256_file(file) == wanted:
                return file
            print(f'{file}: hash mismatch, re-downloading')
            file.unlink()
        self.folder.mkdir(parents=True, exist_ok=True)
        part = file.with_name(f'{file.name}.part')
        self._load(address, part)
        part.replace(file)
        found = sha256_file(file)
        if found != wanted:
            file.unlink()
            sys.exit(f'{file}: sha256 {found} != expected {wanted}; removed')
        return file

    @staticmethod
    def _load(address, part):
        have = part.stat().st_size if part.is_file() else 0
        print(f'download {address}' + f' (from {have})' * bool(have))
        request = urllib.request.Request(address, headers={'Range': f'bytes={have}-'} if have else {})
        try:
            with urllib.request.urlopen(request) as answer:
                goes_on = have and answer.status == 206   # else the server sends all of it again
                with open(part, 'ab' if goes_on else 'wb') as file:
                    shutil.copyfileobj(answer, file)
        except urllib.error.HTTPError as error:
            if error.code != 416:   # nothing after what we have: it was complete
                raise

    def unpack(self, name, members=None, folder=None, strip=0):
        """The folder with the content of an archive. members: patterns for GNU tar, for large archives of which little is
        needed; the first strip parts of their paths go. Unpacked again only when any of this changes."""
        folder = folder or self.unpacked / name
        done, key = folder / '.unpacked', self.pins[name][1]
        if members is not None:
            key = '\n'.join([key, str(strip), *members])
        if done.is_file() and done.read_text(encoding='utf-8') == key:
            return folder
        archive = self.fetch(name)
        shutil.rmtree(folder, ignore_errors=True)
        folder.mkdir(parents=True)
        started = time.monotonic()
        if members is not None:
            run(['tar', '-xf', archive, '-C', folder, f'--strip-components={strip}', '--wildcards', '--no-wildcards-match-slash', *members])
        elif archive.suffix == '.zip':
            with zipfile.ZipFile(archive) as z:
                z.extractall(folder)
        else:
            with tarfile.open(archive) as t:
                t.extractall(folder, filter='data')
        print(f'{name}: unpacked in {time.monotonic() - started:.0f} s')
        done.write_text(key, encoding='utf-8')
        return folder


@dataclass
class Package:
    """A release folder. All paths are relative to it; work is a folder for what does not go into the release."""
    folder: Path
    work: Path
    python: str
    ninja: str
    game: str                      # the name of the game's program
    libraries: tuple = ()          # what has to be beside it, from bin/
    sysroot: Path | None = None    # for the library of the runtime, on Linux; a finished release has its own
    env: dict | None = None        # for the compiler
    probes: tuple = PROBES
    python_options: tuple = ()
    selftest: tuple = ()           # more arguments for the window's test
    start_in: str | Path = '/'     # where the package's Python is started
    python_env: dict | None = field(default=None)

    def __truediv__(self, name):
        return self.folder / name

    # ---- the runtime

    def _build(self, llvm, cpu, *arguments, python=sys.executable, tool=ROOT, sysroot=None):
        """tools/build_game.py with what every build with this package's compiler needs."""
        run([python, tool / 'tools/build_game.py', '--toolchain', llvm, '--cpu', cpu, '--deps', self / 'runtime/deps', '--ninja', self / self.ninja,
             *(['--sysroot', sysroot] if sysroot else []), *arguments], env=self.env)

    def build_runtime(self, llvm, profiles):
        """runtime/: the compiled library for both kinds of processor, and the sources each installation compiles or reads.
        profiles: {game version: file}; the newest version's is used. Returns the folder of the last build."""
        tag, runtime = lifted_version(), self / 'runtime'
        profile = ['--pgo', profiles[max(profiles)]] if profiles else []
        for cpu, library in RUNTIME_LIBS.items():
            folder = self.work / f'rtlib-{cpu}'
            if self.sysroot:
                shutil.rmtree(folder, ignore_errors=True)   # its list of used headers has to be the one of this build
            self._build(llvm, cpu, '--make-runtime-lib', '--version', tag, '--gen', MAIN_ROOT / 'generated' / tag, '--out', folder, *profile,
                        sysroot=self.sysroot)
            shutil.copy2(folder / 'libtotkrt.a', runtime / library)
        copy_tree(ROOT / 'runtime', runtime, lambda name: name.startswith('deps/') or not name.endswith(('.h', '.inc', '.ico')))
        for name in {'tex_astc.c', *build_game.INSTALL_SIDE}:
            shutil.copy2(ROOT / 'runtime' / name, runtime / name)
        runtime_abi.write_abi_files(ROOT / 'runtime', runtime)
        return folder

    # ---- checks

    def check_content(self):
        files = [file for file in sorted(self.folder.rglob('*')) if file.is_file()]
        hits = [f'{file.relative_to(self.folder)}: {problem}' for file in files for problem in check_content.problems_for(file, allow_large=True)]
        if hits:
            sys.exit('game-derived content detected in release folder:\n' + '\n'.join(hits))
        print(f'check_content: {len(files)} files, 0 hits')

    def _ask_python(self, what, arguments, wanted=0, limit=120):
        done = subprocess.run([str(self / self.python), *self.python_options, *map(str, arguments)], cwd=self.start_in, env=self.python_env,
                              capture_output=True, text=True, timeout=limit)
        if done.returncode != wanted or not done.stdout.strip():
            sys.exit(f'{what} failed: exit code {done.returncode}\n{done.stdout[-1000:]}\n{done.stderr[-1000:]}')
        return done.stdout.strip()

    def check_setup(self):
        """Setup starts with only what is in the folder."""
        print(self._ask_python('layout check', ['-c', LAYOUT_CHECK, self.folder], limit=60))
        target = self.work / 'bundle'
        shutil.rmtree(target, ignore_errors=True)
        self._ask_python('command check', ['-m', 'installer.core.command', '--lang', 'en-US', '--dest', target / 'install'], wanted=1)
        print('bundle check: installer.core.command ran and rejected missing inputs cleanly')
        print(self._ask_python('window selftest', ['-m', 'installer.gui', '--selftest', *self.selftest]))

    def prove(self, target, cpu='v3', run_env=None):
        """Builds a game in the folder target the way an installation does, with nothing from outside the package but the
        extracted and lifted game, and runs its probes."""
        tag = lifted_version()
        game, profile = MAIN_ROOT / 'build/extracted' / tag, self / f'data/pgo-{tag}.profdata'
        sysroot = self / 'llvm/sysroot'   # on Linux
        started = time.monotonic()
        self._build(self / 'llvm', cpu, '--runtime', self / 'runtime', '--runtime-lib', self / 'runtime' / RUNTIME_LIBS[cpu], '--version', tag,
                    '--gen', MAIN_ROOT / 'generated' / tag, '--out', target, '--exefs', game / 'exefs', '--romfs', game / 'romfs',
                    '--profile', target / 'profile', *(['--pgo', profile] if profile.is_file() else []),
                    python=self / self.python, tool=self.folder, sysroot=sysroot if sysroot.is_dir() else None)
        print(f'prove: compiled in {time.monotonic() - started:.0f} s')
        copy_files([(self / 'bin' / name, name) for name in self.libraries], target)
        failed = []
        for probe in self.probes:
            done = subprocess.run([str(target / self.game), probe], cwd=target, env=run_env, capture_output=True, text=True, timeout=900)
            print(f'{probe}: exit {done.returncode}: {last_line(done)}')
            failed += [probe] * bool(done.returncode)
        if failed:
            sys.exit(f'probes failed: {failed}')

    # ---- the end

    def start_anew(self):
        if self.folder.exists():
            shutil.rmtree(self.folder)   # what cannot be deleted stops it: old files may not get into a release
        self.folder.mkdir(parents=True)

    def print_sizes(self):
        sizes = {entry.name: dir_size(entry) if entry.is_dir() else entry.stat().st_size for entry in sorted(self.folder.iterdir())}
        for name, size in [*sizes.items(), ('total', sum(sizes.values()))]:
            print(f'  {name:26} {mib(size):>12}')


def programs(folder, magic):
    """The files below folder that begin with magic, links left out."""
    return [file for file in sorted(folder.rglob('*')) if file.is_file() and not file.is_symlink() and starts_with(file, magic)]


def glibc_needed(readelf):
    """The newest glibc version in the output of readelf -V, as numbers."""
    return max((tuple(map(int, version.split('.'))) for version in re.findall(r'GLIBC_(\d+(?:\.\d+)+)', readelf)), default=(0, 0))
