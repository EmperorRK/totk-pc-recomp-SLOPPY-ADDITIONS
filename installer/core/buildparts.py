"""The parts that turn the player's game files into a program: settings, translation, compiling, patches, prompts, colour
looks and shaders. Each runs a tool of the kit (the release folder: tools/, recomp/, runtime/, llvm/, bin/, data/)."""
import functools
import hashlib
import os
import re
import shutil
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from .engine import Failed, Part, replace

WINDOWS = sys.platform == 'win32'
EXE = '.exe' if WINDOWS else ''
GAME = 'totk' + EXE
WORK = Path('build-cache', 'work')      # generated C and objects, kept for the next build
XLATE = ('totk_xlate' + EXE, 'totk_xlate.id')
LIBRARIES = ('SDL3.dll', 'libopus-0.dll') if WINDOWS else ('libSDL3.so.0',)
NINJA = 'totk_ninja.exe' if WINDOWS else 'ninja'
PROMPTS = ('xbox', 'xbox-label', 'xbox-western', 'playstation', 'playstation-xbox', 'playstation-western', 'pc')
SKIPPED = ('__pycache__', '.pytest_cache')


def tag(version):
    return 'v' + version.replace('.', '')


@functools.lru_cache(maxsize=None)
def digest(*paths):
    """One hash over files and folders: their names and contents, not where they are. Read once in a run of Setup."""
    total = hashlib.sha256()
    for path in map(Path, paths):
        files = [path] if path.is_file() else sorted(
            p for p in path.rglob('*') if p.is_file() and not set(p.relative_to(path).parts) & set(SKIPPED))
        for file in files:
            with open(file, 'rb') as f:
                total.update(f'{file.relative_to(path.parent).as_posix()}\0{hashlib.file_digest(f, "sha256").hexdigest()}\n'.encode())
    return total.hexdigest()


def cpu_level():
    """v3 with AVX2, v2 with SSE4.2, None below: the game cannot run there."""
    if WINDOWS:
        import ctypes
        has = ctypes.windll.kernel32.IsProcessorFeaturePresent
        return 'v3' if has(40) else 'v2' if has(38) else None      # PF_AVX2, PF_SSE4_2
    try:
        flags = set(re.search(r'^flags\s*:(.*)$', Path('/proc/cpuinfo').read_text(), re.M)[1].split())
    except (OSError, TypeError):
        return 'v2'
    if flags >= {'avx2', 'fma', 'bmi1', 'bmi2', 'movbe', 'f16c', 'abm'}:
        return 'v3'
    return 'v2' if flags >= {'sse4_2', 'popcnt', 'ssse3'} else None


class Kit:
    """The tools of a release and how to start them. source: where they come from, when root is the game folder's copy of
    them that does not exist yet; what a part is made from is read there."""

    def __init__(self, root, source=None):
        self.root, self.source = Path(root), Path(source or root)
        self.environment = {k: v for k, v in os.environ.items() if not k.startswith(('PYTHON', 'TOTK_', 'CCC_', 'CPATH'))}
        self.environment.update(PYTHONDONTWRITEBYTECODE='1', PYTHONNOUSERSITE='1', PYTHONUTF8='1', PYTHONUNBUFFERED='1')

    def __truediv__(self, path):
        return self.root / path

    @property
    def python(self):
        bundled = self.root / 'python' / ('python.exe' if WINDOWS else 'bin/python3')
        return bundled if bundled.is_file() else Path(sys.executable)

    def tool(self, job, script, *arguments, line=None):
        """Run one of the kit's Python tools; returns its exit code and its last lines."""
        last = []

        def each(text):
            last.append(text)
            del last[:-12]
            if line:
                line(text)
        code = job.run([self.python, self / script, *arguments], each, cwd=self.root, env=self.environment)
        return code, last


class _Build(Part):
    after = ('kit',)

    def __init__(self, kit, version, language='en-US'):
        self.kit, self.version, self.tag, self.language = kit, version, tag(version), language

    def paths(self, job):
        """The two folders with the player's files, as the tools want them."""
        return '--exefs', job.folder / 'exefs', '--romfs', job.folder / 'romfs'


class Settings(_Build):
    """totk.ini: the release's own with the game language filled in. An existing one keeps everything but the language."""
    name, outputs = 'settings', ('totk.ini',)

    def key(self):
        return self.language

    def make(self, job):
        ini = job.folder / 'totk.ini'
        source = ini if ini.is_file() else self.kit / 'totk.ini.example'
        text = source.read_text(encoding='utf-8-sig')
        new = ini.with_name('totk.ini.new')
        new.write_text(with_language(text, self.language), encoding='utf-8')
        replace(new, ini)


def with_language(text, language):
    """text with `locale` and `lang` set in [language]; everything else stays as it is, byte for byte."""
    lines, section, left = text.splitlines(keepends=True), '', {'locale', 'lang'}
    ending = '\r\n' if '\r\n' in text else '\n'
    out, place = [], None
    for line in lines:
        head = re.match(r'\s*\[(.+?)\]', line)
        if head:
            section = head[1].strip().lower()
        setting = re.match(r'\s*(#?)\s*(locale|lang)\s*=', line) if section == 'language' else None
        if setting and setting[2] in left:
            line = f'{setting[2]} = {language}{ending}'
            left.discard(setting[2])
        elif setting and not setting[1]:
            continue        # a second line for the same setting would win over the first
        out.append(line)
        if section == 'language' and line.strip():
            place = len(out)
    if left:
        if place is None:
            out.append(f'{"" if not out or out[-1].endswith(ending) else ending}[language]{ending}')
            place = len(out)
        out[place:place] = [f'{name} = {language}{ending}' for name in sorted(left)]
    return ''.join(out)


class Translate(_Build):
    """The game's ARM code as C."""
    name, needs, heavy = 'translate', ('code-files',), True

    @property
    def outputs(self):
        return ((WORK / 'gen' / self.tag / 'main').as_posix(),)

    def key(self):
        return [self.version, digest(self.kit.source / 'recomp')]

    def make(self, job):
        out = job.folder / WORK / 'gen' / self.tag
        out.mkdir(parents=True, exist_ok=True)
        code, last = self.kit.tool(job, 'recomp/gen.py', '--exefs', job.folder / 'exefs', '--out', out,
                                   '--patches', self.kit / f'recomp/patches-{self.tag}.txt')
        if code:
            raise Failed('translate', '\n'.join(last[-3:]))


class Compile(_Build):
    """The program, linked with the release's runtime library, and what lies beside it."""
    name, needs, heavy = 'compile', ('translate', 'data'), True
    outputs = (GAME, 'romfs-index.bin', XLATE[0], *LIBRARIES)

    def library(self):
        return self.kit / ('runtime/libtotkrt.a' if cpu_level() == 'v3' else 'runtime/libtotkrt-v2.a')

    def profile(self, root):
        path = root / f'data/pgo-{self.tag}.profdata'
        return ['--pgo', path] if path.is_file() else []

    def key(self):
        kit = self.kit.source
        return [cpu_level(), digest(kit / 'runtime', kit / 'tools/build_game.py', *map(Path, self.profile(kit)[1:])),
                digest(*(p for name in (*LIBRARIES, *XLATE) if (p := kit / 'bin' / name).is_file()))]

    def make(self, job):
        level = cpu_level()
        if not level:
            raise Failed('cpu')
        kit, out = self.kit, job.folder / WORK / self.tag
        arguments = ['--version', self.tag, '--cpu', level, '--gen', job.folder / WORK / 'gen' / self.tag, '--out', out,
                     *self.paths(job), '--toolchain', kit / 'llvm', '--ninja', kit / 'bin' / NINJA,
                     '--deps', kit / 'runtime/deps', '--runtime-lib', self.library(), '--portable', *self.profile(kit.root)]
        if not WINDOWS:
            arguments += ['--sysroot', kit / 'llvm/sysroot']

        def line(text):
            step = re.match(r'\[(\d+)/(\d+)\]', text)
            if step:
                job.progress(int(step[1]), int(step[2]), 'steps')
        code, last = kit.tool(job, 'tools/build_game.py', *arguments, line=line)
        if code:    # a compiler that ran out of memory: once more with half the jobs, what is compiled stays
            job.log('compiling again with fewer jobs')
            code, last = kit.tool(job, 'tools/build_game.py', *arguments, '--jobs', max((os.cpu_count() or 4) // 4, 1), line=line)
        if code:
            raise Failed('compile', '\n'.join(last[-3:]))
        if not (out / GAME).is_file():
            raise Failed('output_missing', GAME)
        for source in (*(kit / 'bin' / name for name in (*LIBRARIES, *XLATE)), out / 'romfs-index.bin', out / 'totk.sym'):
            if source.is_file():        # the symbols name the place of a crash in a report
                self.put(source, job.folder / source.name)
        self.put(out / GAME, job.folder / GAME)      # last: a game that is there can start

    @staticmethod
    def put(source, target):
        new = target.with_name(target.name + '.new')
        try:
            shutil.copy2(source, new)
            replace(new, target)
        except PermissionError as error:
            raise Failed('game_running', target.name) from error
        finally:
            new.unlink(missing_ok=True)


class _Patches(_Build):
    needs = ('data',)

    def key(self):
        kit = self.kit.source
        return [self.tag, digest(*(p for name in ('make_romfs_patches.py', 'button_icons.py', 'fast_quick_menu.py', 'ultrawide_layout.py',
                                                   'data') if (p := kit / 'tools' / name).exists()))]

    def one(self, job, folder, *arguments):
        code, last = self.kit.tool(job, 'tools/make_romfs_patches.py', '--version', self.tag, '--romfs', job.folder / 'romfs',
                                   '--out', job.folder / folder, *arguments)
        if code:
            raise Failed('patches', '\n'.join(last[-3:]))


class Patches(_Patches):
    """The changes to the game's data for more than 30 pictures a second."""
    name, outputs = 'patches', ('romfs-patches',)

    def make(self, job):
        self.one(job, 'romfs-patches')


class Prompts(_Patches):
    """The same with the buttons of other controllers and the keyboard. Without them the game shows its own."""
    name, optional, needs = 'prompts', True, ('data', 'settings')
    outputs = tuple('romfs-patches-' + style for style in PROMPTS)

    def make(self, job):
        done = []

        def style(name):
            binds = ('--binds', job.folder / 'totk.ini') if name == 'pc' else ()
            self.one(job, 'romfs-patches-' + name, '--prompts', name, *binds)
            done.append(name)
            job.progress(len(done), len(PROMPTS), 'styles')
        with ThreadPoolExecutor(2) as pool:
            list(pool.map(style, PROMPTS))


class Looks(_Build):
    """The colour looks of the F1 menu."""
    name, optional, outputs = 'looks', True, ('color-luts', 'color-presets')

    def key(self):
        return digest(self.kit.source / 'tools/color_looks.py')

    def make(self, job):
        code, last = self.kit.tool(job, 'tools/color_looks.py', '--dest', job.folder)
        if code:
            raise Failed('looks', '\n'.join(last[-3:]))


class Shaders(_Build):
    """Every shader made ready for this PC's graphics driver, so the game does not stop for them later."""
    name, needs, heavy, optional = 'shaders', ('compile',), True, True
    outputs = ('shader-prepared.bin', 'shader-cache/shader-cache.pack')

    def key(self):
        return digest(self.kit.source / 'data/shader_list.tsv')

    def make(self, job):
        code, last = self.kit.tool(job, 'tools/prepare_shaders.py', job.folder, '--version', self.tag, *self.paths(job),
                                   '--list', self.kit / 'data/shader_list.tsv')
        if code:
            raise Failed('shaders', '\n'.join(last[-3:]))
        code, last = self.kit.tool(job, 'tools/pack_shader_cache.py', job.folder / 'shader-cache')
        if code:
            raise Failed('shaders', '\n'.join(last[-3:]))


ALL = (Settings, Translate, Compile, Patches, Prompts, Looks, Shaders)
