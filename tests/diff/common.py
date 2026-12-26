"""What the tests with a compiler share: the repository, the import paths and the compiler."""
import os
import shutil
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / 'recomp'), str(ROOT / 'tools')]
MSYS_BIN = Path(r'C:\msys64\ucrt64\bin')


def compiler():
    """The clang to use: CC, the one of MSYS2 on Windows, or clang on the PATH."""
    msys = MSYS_BIN / 'clang.exe'
    return os.environ.get('CC') or (str(msys) if msys.is_file() else shutil.which('clang') or 'clang')


def compiler_env():
    """The environment to run it in: clang of MSYS2 finds its DLLs through the PATH."""
    if not MSYS_BIN.is_dir():
        return dict(os.environ)
    return {**os.environ, 'PATH': f'{MSYS_BIN}{os.pathsep}{os.environ.get("PATH", "")}'}


def scratch(name):
    """A new temporary folder for programs that a test builds. All of them are below one folder, so that a virus scanner
    needs one exception only."""
    parent = Path(tempfile.gettempdir()) / 'totk-tests'
    parent.mkdir(exist_ok=True)
    return tempfile.TemporaryDirectory(prefix=f'{name}-', dir=parent, ignore_cleanup_errors=True)
