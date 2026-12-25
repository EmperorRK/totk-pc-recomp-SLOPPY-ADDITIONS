"""Per-user Windows and Linux shortcuts for the installed game."""
import ctypes
import os
import subprocess
import sys
import tempfile
from pathlib import Path

# The fork's product name, the same as recomplauncher.json's "name". It differs from upstream TotK Recomp's, so an
# upstream install on the same machine keeps its own Start menu entry and desktop shortcut.
NAME = 'TotK Recomp SLOPPY ADDITIONS'
DESKTOP_FILE = 'totk-sloppy-additions.desktop'
# The companion window (installer/companion): a Start menu / applications entry only, beside the game's, so it starts
# with the game closed. It runs from the install's build kit (Windows) or the AppImage the setup ran from (Linux).
COMPANION_NAME = 'TotK Companion'
COMPANION_DESKTOP_FILE = 'totk-companion.desktop'


def _folder(csidl: int) -> Path:
    # Ask the shell so redirected desktops and localized folder names work.
    path = ctypes.create_unicode_buffer(260)
    ctypes.oledll.shell32.SHGetFolderPathW(None, csidl | 0x8000, None, 0, path)  # CSIDL_FLAG_CREATE
    if not path.value:
        raise OSError('Windows shell folder unavailable')
    return Path(path.value)


def _save(link: Path, exe: Path, args: str = '', icon: Path | None = None) -> None:
    # Windows Script Host is available through Windows PowerShell without bundling
    # a Python COM package. Keep user paths out of the script text.
    script = """
$ErrorActionPreference = 'Stop'
[Console]::OutputEncoding = [Text.Encoding]::UTF8
$shell = New-Object -ComObject WScript.Shell
$shortcut = $shell.CreateShortcut($env:TOTK_LINK)
$shortcut.TargetPath = $env:TOTK_EXE
$shortcut.Arguments = $env:TOTK_ARGS
$shortcut.WorkingDirectory = [IO.Path]::GetDirectoryName($env:TOTK_EXE)
$shortcut.IconLocation = $env:TOTK_ICON + ',0'
$shortcut.Save()
"""
    powershell = Path(os.environ['SystemRoot']) / 'System32/WindowsPowerShell/v1.0/powershell.exe'
    result = subprocess.run(
        [str(powershell), '-NoProfile', '-NonInteractive', '-Command', script],
        env=dict(os.environ, TOTK_LINK=str(link), TOTK_EXE=str(exe), TOTK_ARGS=args, TOTK_ICON=str(icon or exe)),
        creationflags=subprocess.CREATE_NO_WINDOW, capture_output=True, timeout=15,
        encoding='utf-8', errors='replace')
    if result.returncode or not link.is_file():
        raise OSError(result.stderr.strip() or str(link))


def _desktop_dir() -> Path:
    try:
        result = subprocess.run(['xdg-user-dir', 'DESKTOP'], capture_output=True, timeout=5)
        path = Path(os.fsdecode(result.stdout).rstrip('\n')) if result.returncode == 0 else Path()
    except FileNotFoundError:
        path = Path.home() / 'Desktop'
    # XDG points disabled user directories at HOME.
    if not path.is_absolute() or not path.is_dir() or path.samefile(Path.home()):
        raise OSError('Desktop directory unavailable')
    return path


def _publish(path: Path, data: bytes, mode: int) -> None:
    # Replace the entry atomically, even if an old shortcut is a symlink.
    tmp = tempfile.NamedTemporaryFile(dir=path.parent, delete=False)
    try:
        with tmp:
            tmp.write(data)
        os.chmod(tmp.name, mode)
        os.replace(tmp.name, path)
    finally:
        Path(tmp.name).unlink(missing_ok=True)


def _linux_shortcuts(game: Path, start_menu: bool, desktop: bool) -> list[str]:
    errors = []
    data = Path(os.environ.get('XDG_DATA_HOME', ''))
    if not data.is_absolute():
        data = Path.home() / '.local' / 'share'
    icon = 'applications-games'
    png = Path(__file__).resolve().parents[1] / 'runtime' / 'totk.png'
    if png.is_file():
        try:
            _publish(game / 'totk.png', png.read_bytes(), 0o644)
            icon = str(game / 'totk.png')
        except OSError:
            pass  # The theme icon also works on a read-only install.

    def field(value):
        return str(value).replace('\\', '\\\\').replace('\n', '\\n').replace('\r', '\\r').replace('\t', '\\t')

    # Exec quoting is decoded after desktop-entry string escapes. No shell is involved.
    exe = ''.join('\\' + c if c in '\\"$\x60' else c for c in str(game / 'totk')).replace('%', '%%')
    # GIO checks the first executable before expanding %% in the game path.
    entry = (f'[Desktop Entry]\nType=Application\nName={field(NAME)}\n'
             f'Exec=/usr/bin/env -- "{field(exe)}"\nPath={field(game)}\nIcon={field(icon)}\n'
             'Terminal=false\nCategories=Game;\n').encode()
    if start_menu:
        try:
            apps = data / 'applications'
            apps.mkdir(parents=True, exist_ok=True)
            _publish(apps / DESKTOP_FILE, entry, 0o644)
            companion = companion_entry(game, icon)
            if companion:
                _publish(apps / COMPANION_DESKTOP_FILE, companion, 0o644)
        except OSError as exc:
            errors.append(f'Applications: {exc}')
    if desktop:
        try:
            _publish(_desktop_dir() / DESKTOP_FILE, entry, 0o755)
        except (OSError, subprocess.TimeoutExpired) as exc:
            errors.append(f'Desktop: {exc}')
    return errors


def companion_command(game: Path):
    """(program, arguments) that start the companion for the install game, or None when this setup cannot: Windows
    the build kit's pythonw (its ._pth puts the kit on sys.path), Linux the AppImage file ($APPIMAGE; the mount the setup
    runs from goes away with it). A source checkout makes none."""
    if os.name == 'nt':
        pyw = game / 'build-kit' / 'python' / 'pythonw.exe'
        if pyw.is_file() and (game / 'build-kit' / 'installer' / 'companion' / '__main__.py').is_file():
            return pyw, ['-m', 'installer.companion', '--install', str(game)]
        return None
    appimage = os.environ.get('APPIMAGE', '')
    if appimage and Path(appimage).is_file():
        return Path(appimage).resolve(), ['--companion', '--install', str(game)]
    return None


def companion_entry(game: Path, icon: str):
    cmd = companion_command(game)
    if not cmd:
        return None
    return desktop_entry(COMPANION_NAME, [cmd[0], *cmd[1]], icon, 'Game;Utility;',
                         f'Saves, mods, the map and bug reports for {NAME}')


def desktop_entry(name: str, command: list, icon, categories: str = 'Game;', comment: str = '') -> bytes:
    """A Linux .desktop file that runs command, each argument quoted as the Exec key asks."""
    quote = lambda v: '"' + ''.join('\\' + c if c in '\\"$\x60' else c for c in str(v)).replace('%', '%%') + '"'
    field = lambda v: str(v).replace('\\', '\\\\').replace('\n', '\\n')
    return (f'[Desktop Entry]\nType=Application\nName={field(name)}\n'
            + (f'Comment={field(comment)}\n' if comment else '')
            + f'Exec={field(" ".join(map(quote, command)))}\nIcon={field(icon)}\n'
              f'Terminal=false\nCategories={categories}\n').encode()


def create_shortcuts(game_dir: Path, *, start_menu: bool, desktop: bool) -> list[str]:
    """Return individual failures so one unavailable folder does not block the other."""
    if sys.platform == 'linux' and (start_menu or desktop):
        return _linux_shortcuts(game_dir.absolute(), start_menu, desktop)
    errors = []
    if os.name == 'nt':
        exe = game_dir.absolute() / 'totk.exe'
        for enabled, csidl, name in ((start_menu, 2, 'Programs'), (desktop, 16, 'Desktop')):
            if enabled:
                try:
                    _save(_folder(csidl) / f'{NAME}.lnk', exe)
                    companion = companion_command(game_dir.absolute()) if csidl == 2 else None
                    if companion:
                        args = subprocess.list2cmdline(companion[1])
                        _save(_folder(csidl) / f'{COMPANION_NAME}.lnk', companion[0], args, exe)
                except subprocess.TimeoutExpired:
                    errors.append(f'{name}: PowerShell timeout')
                except OSError as exc:
                    errors.append(f'{name}: {exc}')
    return errors
