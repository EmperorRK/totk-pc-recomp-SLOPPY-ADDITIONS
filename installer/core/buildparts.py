"""The parts that turn the player's game files into a program: settings, translation, compiling, patches, prompts, colour
looks and shaders. Each runs a tool of the kit (the release folder: tools/, recomp/, runtime/, llvm/, bin/, data/)."""
import functools
import hashlib
import os
import re
import shutil
import sys
import threading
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


def setting(ini, name):
    """What a totk.ini says for a setting, as the game reads it: any section, the last line that says something."""
    found = None
    try:
        text = Path(ini).read_text(encoding='utf-8-sig', errors='replace')
    except OSError:
        return None
    for line in text.splitlines():
        if match := re.match(rf'\s*(?:totk_)?{re.escape(name)}\s*=(.*)', line, re.I):
            value = match[1].strip()
            if len(value) > 1 and value[0] == value[-1] == '"':
                value = value[1:-1]
            found = value or found
    return found


def release_of(kit):
    try:
        return (Path(kit) / 'VERSION').read_text(encoding='utf-8').strip()
    except OSError:
        return ''


AUTOMATIC = 'auto'


def with_language(text, language):
    """text with `lang` set in [language]; everything else stays as it is, byte for byte. `auto`, which an earlier Setup
    recorded for a game that follows the system, is no value for totk.ini: such a file has no line for it."""
    lines, section, left = text.splitlines(keepends=True), '', {'lang'}
    ending = '\r\n' if '\r\n' in text else '\n'
    out, place = [], None
    for line in lines:
        head = re.match(r'\s*\[(.+?)\]', line)
        if head:
            section = head[1].strip().lower()
        if language == AUTOMATIC:
            if not (section == 'language' and re.match(r'\s*lang\s*=', line)):
                out.append(line)
            continue
        setting = re.match(r'\s*(#?)\s*(lang)\s*=', line) if section == 'language' else None
        if setting and setting[2] in left:
            line = f'{setting[2]} = {language}{ending}'
            left.discard(setting[2])
        elif setting and not setting[1]:
            continue        # a second line for the same setting would win over the first
        out.append(line)
        if section == 'language' and line.strip():
            place = len(out)
    if left and language != AUTOMATIC:
        if place is None:
            out.append(f'{"" if not out or out[-1].endswith(ending) else ending}[language]{ending}')
            place = len(out)
        out[place:place] = [f'{name} = {language}{ending}' for name in sorted(left)]
    return ''.join(out)


CODE_FILES = ('cheats.status', 'exefs.status', 'exefs.data', 'plugins.status')     # what is built in, for the game
CODE_FOLDERS = {'exefs', 'cheats', 'exefs_patches'}
TITLE = '0100F2C0115B6000'
EXEFS = ('exefs', f'atmosphere/contents/{TITLE}/exefs', f'contents/{TITLE}/exefs', f'{TITLE}/exefs')


def mod_roots(folder):
    """The folders that hold mods with code: the player's own and what the merge took out of archives."""
    merged = Path(folder) / 'build-cache/mods-merged'
    roots = [Path(folder) / 'mods'] + ([merged / 'extracted'] if (merged / 'merge.stamp').is_file() else [])
    return sorted((mod for root in roots if root.is_dir() for mod in root.iterdir() if mod.is_dir()), key=lambda m: m.name)


def code_files(folder):
    """The files with code of all mods, on or off: every one is built in, so the switch in the game needs no build."""
    out = []
    for mod in mod_roots(folder):
        for here, folders, files in os.walk(mod):
            # the game files of a mod can be tens of thousands and hold no code
            folders[:] = sorted(f for f in folders if not f.lower().startswith('romfs') and f != 'switch-only')
            if {part.lower() for part in Path(here).relative_to(mod).parts} & CODE_FOLDERS:
                out += [Path(here, name) for name in sorted(files)]
    return out


def plugins_of(folder):
    """The plugins (exefs/subsdk*) among them, in the order tools/exefs_plugins.py lists them."""
    out = []
    for mod in mod_roots(folder):
        exefs = next((mod / place for place in EXEFS if (mod / place).is_dir()), None)
        if exefs:
            out += [f for f in sorted(exefs.iterdir(), key=lambda f: f.name.lower())
                    if f.is_file() and f.name.lower().startswith('subsdk')]
    return out


class _Code(_Build):
    """What translating and compiling share: a mod's plugin has to run once in a build of its own before the last one."""

    def __init__(self, kit, version, language, folder):
        super().__init__(kit, version, language)
        self.folder = Path(folder)
        self.gen, self.out = WORK / 'gen' / self.tag, WORK / self.tag
        self.left_out = WORK / 'gen' / (self.tag + '-left-out.txt')

    def translate(self, job, mods=True):
        """C from the game's code, the built-in changes and those of the mods."""
        folder, parts = job.folder, job.folder / WORK / 'gen' / (self.tag + '-changes')
        shutil.rmtree(parts, ignore_errors=True)
        none = parts / 'none/mods'
        none.mkdir(parents=True)
        source, exefs = folder / 'mods' if mods and (folder / 'mods').is_dir() else none, folder / 'exefs'
        self.step(job, 'cheats', 'tools/cheats.py', '--exefs', exefs, '--mods', source, '--patches',
                  self.kit / f'recomp/patches-{self.tag}.txt', '--out', parts / 'cheats.txt', '--status', parts / 'cheats.status')
        self.step(job, 'patches', 'tools/exefs_patches.py', '--exefs', exefs, '--mods', source, '--patches',
                  parts / 'cheats.txt', '--out', parts / 'changes.txt', '--status', parts / 'exefs.status',
                  '--data', parts / 'exefs.data')
        changes, plugins = parts / 'changes.txt', plugins_of(folder) if mods else []
        if plugins:
            changes = self.try_plugins(job, parts, source, plugins)
        else:
            (parts / 'plugins.status').write_text('', encoding='utf-8')
        self.lift(job, changes, plugins)
        self.step(job, 'constants', 'tools/exefs_patches.py', '--exefs', exefs, '--status', parts / 'exefs.status',
                  '--data', parts / 'exefs.data', '--folded', folder / self.gen / 'main/folded.txt')
        (folder / 'build-cache/plugins.stale').unlink(missing_ok=True)

    def try_plugins(self, job, parts, mods, plugins):
        """Build the game with the plugins, run the start of each alone and write down what it changes. A start that calls
        into the middle of a function needs that place translated as a function of its own: again with it."""
        known, more = set(), parts / 'entries.txt'
        for _ in range(5):
            text = (parts / 'changes.txt').read_text(encoding='utf-8')
            (parts / 'trial.txt').write_text(text + ''.join(sorted(known)), encoding='utf-8')
            self.lift(job, parts / 'trial.txt', plugins, '--pre-init-plugins')
            self.build(job)
            for name in LIBRARIES:
                self.put(self.kit / 'bin' / name, job.folder / self.out / name)
            code, last = self.kit.tool(job, 'tools/exefs_plugins.py', '--exe', job.folder / self.out / GAME, '--out',
                                       parts / 'plugins', '--mods', mods, '--exefs', job.folder / 'exefs', '--patches',
                                       parts / 'trial.txt', '--patches-out', parts / 'plugins.txt', '--status',
                                       parts / 'plugins.status', '--entries-out', more)
            if code not in (0, 1):          # 1: one or more plugins were refused, the status says why
                raise Failed('translate', '\n'.join(last[-3:]))
            found = set(more.read_text(encoding='utf-8').splitlines(keepends=True)) if more.is_file() else set()
            if found <= known:
                break
            known |= found
        return parts / 'plugins.txt'

    def step(self, job, what, script, *arguments):
        code, last = self.kit.tool(job, script, *arguments)
        if code:
            raise Failed('translate', '\n'.join([what, *last[-3:]]))

    def lift(self, job, changes, plugins, *more):
        out = job.folder / self.gen
        out.mkdir(parents=True, exist_ok=True)
        arguments = ['--exefs', job.folder / 'exefs', '--out', out, '--patches', changes, *more]
        if plugins:
            arguments += ['--plugins', ','.join(map(str, plugins))]
        code, last = self.kit.tool(job, 'recomp/gen.py', *arguments)
        if code:        # a worker can fall to bad memory; what is translated stays
            job.log('translating again')
            code, last = self.kit.tool(job, 'recomp/gen.py', *arguments)
        if code:
            raise Failed('translate', '\n'.join(last[-3:]))

    def build(self, job):
        level = cpu_level()
        if not level:
            raise Failed('cpu')
        kit = self.kit
        arguments = ['--version', self.tag, '--cpu', level, '--gen', job.folder / self.gen, '--out', job.folder / self.out,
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
        if not (job.folder / self.out / GAME).is_file():
            raise Failed('output_missing', GAME)

    def without_mods(self, job, error):
        """The game without the mods' code: better than no game. The next run of Setup tries them again."""
        self.translate(job, mods=False)
        (job.folder / self.left_out).write_text(f'{error.reason}\n{error.detail}\n', encoding='utf-8')
        job.warn('mod_code', error.detail)

    def library(self):
        return self.kit / ('runtime/libtotkrt.a' if cpu_level() == 'v3' else 'runtime/libtotkrt-v2.a')

    def profile(self, root):
        path = root / f'data/pgo-{self.tag}.profdata'
        return ['--pgo', path] if path.is_file() else []


class Translate(_Code):
    """The game's ARM code as C, with the mods' code in it."""
    name, needs, heavy = 'translate', ('code-files',), True

    @property
    def after(self):        # the first install has no mods and need not wait for the game data
        return ('kit', 'data', 'settings', 'mods') if (self.folder / 'mods').is_dir() else ('kit',)

    @property
    def outputs(self):
        changes = self.gen.with_name(self.tag + '-changes')
        return (self.gen / 'main').as_posix(), *((changes / name).as_posix() for name in CODE_FILES)

    def ready(self, folder):
        return not (folder / 'build-cache/plugins.stale').exists() and not (folder / self.left_out).exists()

    def key(self):
        kit, files = self.kit.source, code_files(self.folder)
        listed = [[f.relative_to(self.folder).as_posix(), digest(f)] for f in files]
        where = str(self.folder.resolve()) if plugins_of(self.folder) else ''   # a build names its plugins by their full path
        return [self.version, digest(kit / 'recomp', *(kit / 'tools' / name for name in (
            'modcode.py', 'cheats.py', 'exefs_patches.py', 'exefs_plugins.py', 'plugin_record.py', 'plugin_hooks.py', 'plugin_code.py'))), listed, where]

    def make(self, job):
        (job.folder / self.left_out).unlink(missing_ok=True)
        try:
            self.translate(job)
        except Failed as error:
            job.check()
            if not code_files(job.folder):
                raise
            self.without_mods(job, error)


class Compile(_Code):
    """The program, linked with the release's runtime library, and what lies beside it."""
    name, needs, heavy = 'compile', ('translate', 'data'), True
    outputs = (GAME, 'romfs-index.bin', XLATE[0], *LIBRARIES, 'build-cache/exefs.status', 'build-cache/exefs.data')

    def key(self):
        kit = self.kit.source
        # The release too: the program holds the version the menu shows and the update check compares
        return [cpu_level(), release_of(kit), digest(kit / 'runtime', *(kit / f'tools/{name}.py' for name in (
            'build_game', 'build_file', 'build_kit', 'build_objects', 'build_parts', 'romfs_index')), *map(Path, self.profile(kit)[1:])),
                digest(*(p for name in (*LIBRARIES, *XLATE) if (p := kit / 'bin' / name).is_file()))]

    def make(self, job):
        kit, out = self.kit, job.folder / self.out
        try:
            self.build(job)
        except Failed as error:
            job.check()
            if error.reason != 'compile' or (job.folder / self.left_out).exists() or not code_files(job.folder):
                raise
            self.without_mods(job, error)
            self.build(job)
        if (job.folder / XLATE[0]).is_file() and digest(job.folder / XLATE[0]) != digest(kit / 'bin' / XLATE[0]):
            # Another shader translator reads none of the old one's results: they would only take space
            shutil.rmtree(job.folder / 'shader-cache', ignore_errors=True)
            (job.folder / 'shader-prepared.bin').unlink(missing_ok=True)
        for source in (*(kit / 'bin' / name for name in (*LIBRARIES, *XLATE)), out / 'romfs-index.bin', out / 'totk.sym'):
            if source.is_file():        # the symbols name the place of a crash in a report
                self.put(source, job.folder / source.name)
        for name in CODE_FILES:
            self.put(job.folder / self.gen.with_name(self.tag + '-changes') / name, job.folder / 'build-cache' / name)
        self.put(out / GAME, job.folder / GAME)      # last: a game that is there can start


def own_keys(folder):
    """The lines of totk.ini that give keys and buttons another place."""
    try:
        text = (folder / 'totk.ini').read_text(encoding='utf-8-sig', errors='replace')
    except OSError:
        return ''
    return ''.join(line.strip() + '\n' for line in text.splitlines() if re.match(r'\s*(totk_)?bind_\w+\s*=', line, re.I))


class _Patches(_Build):
    needs, again = ('data',), threading.Lock()

    def key(self):
        kit = self.kit.source
        return [self.tag, digest(*(p for name in ('make_romfs_patches.py', 'button_icons.py', 'fast_quick_menu.py', 'ultrawide_layout.py',
                                                   'data') if (p := kit / 'tools' / name).exists()))]

    def one(self, job, folder, *arguments):
        def run():
            return self.kit.tool(job, 'tools/make_romfs_patches.py', '--version', self.tag, '--romfs', job.folder / 'romfs',
                                 '--out', job.folder / folder, *arguments)
        code, last = run()
        if code:        # a PC short of memory for a moment: once more, one folder at a time
            job.check()
            with self.again:
                code, last = run()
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
    drawn = 'build-cache/prompts-keys.txt'      # the player's own keys, as the pictures show them

    def ready(self, folder):
        try:
            return (folder / self.drawn).read_text(encoding='utf-8') == own_keys(folder)
        except OSError:
            return False

    def make(self, job):
        done, keys = [], own_keys(job.folder)

        def style(name):
            binds = ('--binds', job.folder / 'totk.ini') if name == 'pc' else ()
            self.one(job, 'romfs-patches-' + name, '--prompts', name, *binds)
            done.append(name)
            job.progress(len(done), len(PROMPTS), 'styles')
        with ThreadPoolExecutor(2) as pool:
            list(pool.map(style, PROMPTS))
        (job.folder / self.drawn).write_text(keys, encoding='utf-8')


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
    """Every shader made ready for this PC's graphics driver, so the game does not stop for them later.

    The finished program makes them, but they do not depend on all of it: a mod with code or a release with another menu
    keeps them."""
    name, needs, after, heavy, optional = 'shaders', ('code-files', 'data'), ('compile',), True, True
    outputs = ('shader-prepared.bin', 'shader-cache/shader-cache.pack')

    def key(self):
        kit = self.kit.source
        about = kit / 'runtime/shader-abi.sha256'       # one hash over what shaders and pipelines are made with
        return digest(about if about.is_file() else kit / 'runtime', kit / 'data/shader_list.tsv',
                      *(p for name in XLATE if (p := kit / 'bin' / name).is_file()),
                      *(p for name in ('prepare_shaders.py', 'shader_census.py', 'pack_shader_cache.py')
                        if (p := kit / 'tools' / name).is_file()))

    def make(self, job):
        code, last = self.kit.tool(job, 'tools/prepare_shaders.py', job.folder, '--version', self.tag, *self.paths(job),
                                   '--list', self.kit / 'data/shader_list.tsv')
        if code:
            raise Failed('shaders', '\n'.join(last[-3:]))
        code, last = self.kit.tool(job, 'tools/pack_shader_cache.py', job.folder / 'shader-cache')
        if code:
            raise Failed('shaders', '\n'.join(last[-3:]))


ALL = (Settings, Translate, Compile, Patches, Prompts, Looks, Shaders)
