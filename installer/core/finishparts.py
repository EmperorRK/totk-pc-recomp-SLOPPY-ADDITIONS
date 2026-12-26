"""The parts around the game itself: the build kit, downloads, the last check, shortcuts and the files that tell the game,
the Companion and the next Setup about this folder."""
import ctypes
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import time
import urllib.request
from pathlib import Path

from .buildparts import GAME, WINDOWS, _Build, digest, release_of
from .engine import RECORD, Failed, Part, read_json, replace, write_json

KIT = 'build-kit'
KIT_ITEMS = ('python', 'llvm', 'runtime', 'bin', 'recomp', 'tools', 'data', 'installer', 'licenses', 'VERSION',
             'THIRD_PARTY_NOTICES.md', 'LICENSE', 'totk.ini.example', 'release-files.json')
SHORTCUT = 'TotK Recomp SLOPPY ADDITIONS'       # differs from the original project's, whose game may be here too
DESKTOP_FILE = 'totk-sloppy-additions.desktop'
COMPANION, COMPANION_FILE = 'TotK Companion', 'totk-companion.desktop'
# Our parts under the names the Companion, the mod merge and the problem report look for
OLD_NAMES = {'code-files': 'extract', 'translate': 'lift', 'compile': 'compile', 'patches': 'romfs_patches',
             'prompts': 'pc_prompts', 'shapes': 'shapes', 'shaders': 'prepare_shaders', 'kit': 'kit'}


class KitCopy(Part):
    """The release's tools in the game folder: the game builds itself again with them when a mod changes its code.

    A file that did not change keeps its time. The build tool goes by time, so a fresh copy would compile everything."""
    name, outputs = 'kit', (KIT + '/VERSION',)

    def __init__(self, source):
        self.source = Path(source)

    def files(self, root):
        """What the release lists. A folder that a newer release was unpacked over, as the update in the game does, still has
        files of the older one, and an old runtime source beside the new library does not link."""
        listed = read_json(root / 'release-files.json').get('files')
        found = self.there(root)
        return found if not listed else (name for name in found if name in listed or name == 'release-files.json')

    def there(self, root):
        for item in KIT_ITEMS:
            path = root / item
            if path.is_file():
                yield item
            elif path.is_dir():
                yield from (p.relative_to(root).as_posix() for p in path.rglob('*')
                            if p.is_file() and '__pycache__' not in p.parts)

    def key(self):
        listed = self.source / 'release-files.json'
        return digest(listed) if listed.is_file() else digest(self.source / 'VERSION')

    def make(self, job):
        target = job.folder / KIT
        if target.exists() and os.path.samefile(target, self.source):
            return              # started from the kit itself
        new, old = job.folder / (KIT + '.new'), job.folder / (KIT + '.old')
        if old.is_dir() and not target.is_dir():        # killed between the two renames of an earlier run
            replace(old, target)
        for left in (new, old):
            if left.exists():
                shutil.rmtree(left)
        files = list(self.files(self.source))
        for n, name in enumerate(files, 1):
            source, here = self.source / name, target / name
            (new / name).parent.mkdir(parents=True, exist_ok=True)
            if here.is_file() and here.stat().st_size == source.stat().st_size and _sha(here) == _sha(source):
                try:
                    os.link(here, new / name)
                except OSError:             # a disk without links: a copy with the old time does the same
                    shutil.copy2(here, new / name)
            else:
                shutil.copy2(source, new / name)
            job.progress(n, len(files), 'files')
        if target.is_dir():
            replace(target, old)
        try:
            replace(new, target)
        except OSError:
            if old.is_dir():
                replace(old, target)
            raise Failed('folder_refused', KIT) from None
        shutil.rmtree(old, ignore_errors=True)          # what is held open goes with the next run


def _sha(path):
    with open(path, 'rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


class Download(Part):
    """Files from their maker's own site, checked against a known size and hash. The player's own copy stays."""
    optional = True

    def key(self):
        return [entry[2] for entry in self.files]

    @property
    def outputs(self):
        return tuple(entry[0] for entry in self.files)

    def make(self, job):
        if all((job.folder / name).is_file() for name, *_ in self.files):
            job.log('kept what is there')
            return
        total, done, ready = sum(size for _, size, _ in self.files), 0, []
        try:
            for name, size, sha in self.files:
                new = job.folder / (name + '.new')
                ready.append((new, job.folder / name))
                digest_, got = hashlib.sha256(), 0
                with urllib.request.urlopen(self.site + name, timeout=30) as answer, open(new, 'wb') as f:
                    while block := answer.read(1 << 18):
                        f.write(block)
                        digest_.update(block)
                        got += len(block)
                        if got > size:
                            break
                        job.progress((done + got) / 1e6, total / 1e6, 'mb')
                if (got, digest_.hexdigest()) != (size, sha):
                    raise Failed('download_other', name)
                done += size
            for new, target in ready:       # all or none
                replace(new, target)
        except OSError as error:
            raise Failed('download', str(getattr(error, 'reason', error))) from error
        finally:
            for new, _ in ready:
                new.unlink(missing_ok=True)


class Dlss(Download):
    name = 'dlss'
    site = 'https://raw.githubusercontent.com/NVIDIA/DLSS/v310.9.1/lib/Windows_x86_64/rel/'
    files = (('nvngx_dlss.dll', 58956912, '3975567b8943c53acce397f2b72380092f84f162d00b0d2c7d08a1025c563983'),)


class Fsr(Download):
    name = 'fsr'
    site = ('https://raw.githubusercontent.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/v2.4.0/Kits/FidelityFX/signedbin/')
    files = (('amd_fidelityfx_loader_vk.dll', 39184, '38a56a01fb3565c0757d9f5c1e4e69de4b65e5f2e5769b323b200dc1f142bab9'),
             ('amd_fidelityfx_upscaler_vk.dll', 36135696, '4a7e895af6e0b615d40a84d59eb8c2b1054ad91cdd0c739567940270d51bdab7'))


class Verify(Part):
    """Read the game data once more from the disk: a bad disk or memory shows here and not as a crash later."""
    name, heavy = 'verify', True
    needs, after = ('data',), ('compile', 'patches', 'prompts', 'shapes', 'shaders')

    def __init__(self, want):
        self.want = want

    def make(self, job):
        total, sha = self.want['size'], hashlib.sha256()
        done = 0
        with open(job.folder / 'romfs/romfs.bin', 'rb', buffering=0) as f:
            while block := f.read(8 << 20):
                sha.update(block)
                done += len(block)
                job.progress(min(done, total), total, 'bytes')
        if done != total or sha.hexdigest() != self.want['sha256']:
            job.forget('data')
            raise Failed('data_changed')


class Finish(_Build):
    """totk-install.json and build-cache/rebuild.txt, the last files: with them the folder is an install."""
    name, needs = 'finish', ('compile', 'patches', 'verify')
    after = ('kit', 'prompts', 'shapes', 'shaders', 'looks', 'settings', 'dlss', 'fsr', 'mods', 'zgw', 'ground')
    outputs = ('totk-install.json', 'build-cache/rebuild.txt')

    def __init__(self, kit, version, language, source):
        super().__init__(kit, version, language)
        self.source = source

    def release(self):
        return release_of(self.kit.source)

    def key(self):
        return [self.release(), self.language, os.environ.get('APPIMAGE')]

    def make(self, job):
        now, record = time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime()), read_json(job.folder / RECORD)
        steps = {OLD_NAMES[name]: {'key': 'own-setup', 'release': self.release(), 'finished': now, 'seconds': entry['seconds']}
                 for name, entry in record.items() if name in OLD_NAMES}
        inputs = dict(self.source.get('inputs') or {})      # a rebuild knows them from the install before
        for kind in () if inputs else ('base', 'update'):
            path = Path(self.source[kind])
            info = path.stat()
            inputs[kind] = {'name': path.name, 'size': info.st_size, 'mtime_ns': info.st_mtime_ns}
        command = job.folder / 'build-cache/rebuild.txt'
        command.write_text('\n'.join(rebuild_command(self.kit.root, job.folder)) + '\n', encoding='utf-8')
        write_json(job.folder / 'totk-install.json', {'format': 1, 'release': self.release(), 'inputs': inputs, 'steps': steps,
                                                      'version': self.version, 'lang': self.language})


def rebuild_command(tools, folder):
    """The command the game starts to build itself again, one argument a line. Paths inside the folder are relative, so
    the folder can move. The game looks for the program, -c and the tools' folder at these places."""
    if os.environ.get('APPIMAGE'):
        return [os.environ['APPIMAGE'], '--rebuild', str(folder)]
    inside = (folder / KIT).is_dir()
    root = KIT if inside else str(tools)
    separator = '\\' if WINDOWS else '/'
    python = separator.join((root, 'python', 'pythonw.exe' if WINDOWS else 'bin/python3'))
    start = ('import os, sys; root = os.path.abspath(sys.argv.pop(1)); sys.path.insert(0, root); '
             'import runpy; runpy.run_module("installer.core.window", None, "__main__", True)')
    return [python, '-c', start, root, '--root', root, '--rebuild', '.']


# ---- shortcuts, made by the window after an install; a rebuild leaves them alone

def shortcuts(folder, desktop=True):
    """The game and the Companion in the Start menu and, when wanted, the game on the desktop. Returns the paths; raises
    OSError."""
    folder = Path(folder).absolute()
    icon, companion = _icon(folder), companion_command(folder)
    wanted = [(_menu, SHORTCUT, DESKTOP_FILE, [folder / GAME])]
    if companion:
        wanted.append((_menu, COMPANION, COMPANION_FILE, companion))
    if desktop:
        wanted.append((_desktop, SHORTCUT, DESKTOP_FILE, [folder / GAME]))
    return [_shortcut(place(), label, file, command, folder, icon) for place, label, file, command in wanted]


def desktop_shortcut(folder, label, command):
    """One more shortcut on the desktop, which runs command. Its path; raises OSError."""
    folder = Path(folder).absolute()
    return _shortcut(_desktop(), label, label + '.desktop', command, folder, _icon(folder))


def companion_command(folder):
    """The program and arguments that open the Companion for this game, or None: a checkout of the source has none."""
    folder = Path(folder).absolute()
    if WINDOWS:
        python, page = folder / KIT / 'python/pythonw.exe', folder / KIT / 'installer/companion/__main__.py'
        return [python, '-m', 'installer.companion', '--install', folder] if python.is_file() and page.is_file() else None
    image = os.environ.get('APPIMAGE')
    return [image, '--companion', '--install', folder] if image and Path(image).is_file() else None


def _shortcut(place, label, file, command, folder, icon):
    place.mkdir(parents=True, exist_ok=True)
    if WINDOWS:
        return _link(place / (label + '.lnk'), command, folder, icon)
    path, new = place / file, place / (file + '.new')
    new.write_text(desktop_entry(label, command, folder, icon), encoding='utf-8', newline='\n')
    new.chmod(0o755)
    replace(new, path)
    return path


def desktop_entry(label, command, folder, icon):
    """A Linux desktop file. An argument is quoted for the command line first, then every value for the file itself."""
    def value(text):
        return str(text).replace('\\', '\\\\').replace('\n', '\\n').replace('\t', '\\t').replace('\r', '\\r')

    def argument(text):
        return '"' + re.sub(r'(["`$\\])', r'\\\1', str(text)).replace('%', '%%') + '"'
    # Through env: a desktop looks for the first program before it turns %% back into %, and leaves out an entry
    # whose program it does not find.
    line = ' '.join(['/usr/bin/env', '--', *map(argument, command)])
    return (f'[Desktop Entry]\nType=Application\nName={value(label)}\nExec={value(line)}\nPath={value(folder)}\n'
            f'Icon={value(icon)}\nCategories=Game;\nTerminal=false\n')


def _icon(folder):
    """Windows takes the picture inside the game's program. On Linux the game folder gets one: the AppImage is not
    there any more when the menu wants to draw it."""
    if WINDOWS:
        return folder / GAME
    source, icon = Path(__file__).resolve().parents[2] / 'runtime/totk.png', folder / 'totk.png'
    try:
        shutil.copyfile(source, icon)
    except OSError:
        pass
    return icon if icon.is_file() else 'applications-games'


def _menu():
    if WINDOWS:
        return _known_folder('A77F5D77-2E2B-44C3-A6A2-ABA601054A51')            # the Start menu's programs
    data = Path(os.environ.get('XDG_DATA_HOME') or '')
    return (data if data.is_absolute() else Path.home() / '.local/share') / 'applications'


def _desktop():
    if WINDOWS:
        return _known_folder('B4BFCC3A-DB2C-424C-B029-7FE99A87C641')
    config, place = Path(os.environ.get('XDG_CONFIG_HOME') or Path.home() / '.config') / 'user-dirs.dirs', None
    try:
        for line in config.read_text(encoding='utf-8').splitlines():
            if line.startswith('XDG_DESKTOP_DIR='):
                place = Path(line.partition('=')[2].strip().strip('"').replace('$HOME', str(Path.home())))
    except OSError:
        pass
    place = place or Path.home() / 'Desktop'
    if place == Path.home():            # how a player without a desktop folder has it set
        raise FileNotFoundError('desktop')
    return place


def _known_folder(name):
    from .pickers import com_guid
    ole, shell, found = ctypes.OleDLL('ole32'), ctypes.OleDLL('shell32'), ctypes.c_wchar_p()
    shell.SHGetKnownFolderPath(com_guid(name), 0, None, ctypes.byref(found))
    try:
        return Path(found.value)
    finally:
        ole.CoTaskMemFree(found)


def _link(path, command, folder, icon):
    from ctypes import byref, c_int, c_ulong, c_void_p, c_wchar_p
    from .pickers import com_call as call, com_guid as guid
    ole, link, file = ctypes.OleDLL('ole32'), c_void_p(), c_void_p()
    program, *arguments = map(str, command)
    ole.CoInitializeEx(None, 2)
    try:
        ole.CoCreateInstance(guid('00021401-0000-0000-C000-000000000046'), None, 1,
                             guid('000214F9-0000-0000-C000-000000000046'), byref(link))
        # IShellLinkW: 9 working folder, 11 arguments, 17 icon, 20 program; IPersistFile: 6 save
        call(link, 20, program, types=(c_wchar_p,))
        call(link, 11, subprocess.list2cmdline(arguments), types=(c_wchar_p,))
        call(link, 9, str(folder), types=(c_wchar_p,))
        call(link, 17, str(icon), 0, types=(c_wchar_p, c_int))
        call(link, 0, guid('0000010b-0000-0000-C000-000000000046'), byref(file), types=(c_void_p, c_void_p))
        call(file, 6, str(path), 1, types=(c_wchar_p, c_int))
        return path
    finally:
        for thing in (file, link):
            if thing:
                call(thing, 2, result=c_ulong)
        ole.CoUninitialize()
