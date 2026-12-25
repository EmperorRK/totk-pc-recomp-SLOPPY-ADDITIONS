"""Packs the Linux ZGW converter (tools/zgw/linux/zgw_converter.py) as ZGW-Converter-x86_64.AppImage.

The AppImage holds a python-build-standalone CPython with tkinter, the converter, and an AppRun that starts it: the
window by default, the command line with arguments (--check GAME, --source DIR --game DIR, ...). The download pins
follow tools/make_release_linux.py, which packs the game's AppImage: the same Python release (its stripped build),
appimagetool and static type-2 runtime, so no libfuse2 is needed on the host. Standard library only, so the release workflow runs it with the
runner's python3; Pillow, when present, makes the icon from runtime/totk.ico.

    python3 tools/make_zgw_appimage.py --out dist/ZGW-Converter-x86_64.AppImage [--version v1.6.0]
"""
import argparse
import hashlib
import os
import shutil
import struct
import subprocess
import sys
import tarfile
import tempfile
import urllib.request
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import license_texts  # noqa: E402

PINS = {   # the release and tools of tools/make_release_linux.py PINS; the Python is that release's stripped build
    'python': ('https://github.com/astral-sh/python-build-standalone/releases/download/20261026/'
               'cpython-3.14.10%2B20261026-x86_64-unknown-linux-gnu-install_only_stripped.tar.gz',
               '4d3c16c59ed0802a3d1d34d8bce504b15ceeaff39d62dadecc6a9fa803412aed'),
    'appimagetool': ('https://github.com/AppImage/appimagetool/releases/download/1.9.1/appimagetool-x86_64.AppImage',
                     'ed4ce84f0d9caff66f50bcca6ff6f35aae54ce8135408b3fa33abfc3cb384eb0'),
    'runtime': ('https://github.com/AppImage/type2-runtime/releases/download/20251108/runtime-x86_64',
                '2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d'),
}

# The parts of the standard library the converter never uses: tests, the IDLE editor, pip and the headers, and _dbm,
# which holds Berkeley DB: its licence would ask for the source of what uses it.
DROP = ['include', 'share', 'bin/idle3', 'bin/pydoc3', 'bin/pip', 'bin/pip3',
        'lib/python3.14/lib-dynload/_dbm.cpython-314-x86_64-linux-gnu.so']
DROP_LIB = ['test', 'idlelib', 'ensurepip', 'lib2to3', 'pydoc_data', 'site-packages', 'turtledemo', 'unittest',
            'config-3.14-x86_64-linux-gnu', 'tkinter/test']

APPRUN = r'''#!/bin/sh
# The ZGW converter: the window, or the command line when arguments are given (--help lists them).
HERE="$(dirname "$(readlink -f "$0")")"
export PYTHONDONTWRITEBYTECODE=1
export PYTHONNOUSERSITE=1
for d in "$HERE"/python/lib/tcl[0-9]*; do [ -d "$d" ] && export TCL_LIBRARY="$d"; done
for d in "$HERE"/python/lib/tk[0-9]*; do [ -d "$d" ] && export TK_LIBRARY="$d"; done
exec "$HERE/python/bin/python3" -I "$HERE/zgw_converter.py" "$@"
'''

DESKTOP = '''[Desktop Entry]
Type=Application
Name=ZGW for TotK Recomp
Comment=Installs a TKMM merge of ZGW into TotK Recomp
Exec=AppRun
Icon=zgw-converter
Categories=Game;
Terminal=false
'''


def fetch(name, cache):
    url, want = PINS[name]
    path = cache / url.rsplit('/', 1)[1].replace('%2B', '+')
    if not (path.is_file() and hashlib.sha256(path.read_bytes()).hexdigest() == want):
        print(f'download {url}', flush=True)
        cache.mkdir(parents=True, exist_ok=True)
        with urllib.request.urlopen(url) as r, open(path, 'wb') as f:
            shutil.copyfileobj(r, f)
        got = hashlib.sha256(path.read_bytes()).hexdigest()
        if got != want:
            path.unlink()
            sys.exit(f'{url}: sha256 {got}, pinned {want}')
    return path


def png(size=64, rgb=(0x2e, 0x7d, 0x32)):
    """A plain square PNG: the icon when Pillow is not there."""
    raw = b''.join(b'\0' + bytes(rgb) * size for _ in range(size))

    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data) & 0xFFFFFFFF)
    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', size, size, 8, 2, 0, 0, 0)) +
            chunk(b'IDAT', zlib.compress(raw, 9)) + chunk(b'IEND', b''))


def write_icon(path):
    try:
        from PIL import Image
        with Image.open(ROOT / 'runtime' / 'totk.ico') as ico:
            ico.size = max(ico.ico.sizes())
            ico.convert('RGBA').resize((256, 256)).save(path)
    except Exception:
        path.write_bytes(png())


def build(out, version, cache):
    with tempfile.TemporaryDirectory() as tmp:
        app = Path(tmp) / 'AppDir'
        app.mkdir()
        with tarfile.open(fetch('python', cache)) as tar:
            tar.extractall(app, filter='tar') if hasattr(tarfile, 'data_filter') else tar.extractall(app)
        py = app / 'python'
        for rel in DROP:
            p = py / rel
            shutil.rmtree(p, ignore_errors=True) if p.is_dir() else p.unlink(missing_ok=True)
        lib = py / 'lib' / 'python3.14'
        for rel in DROP_LIB:
            shutil.rmtree(lib / rel, ignore_errors=True)
        for cache_dir in list(lib.rglob('__pycache__')):
            shutil.rmtree(cache_dir, ignore_errors=True)
        (lib / 'site-packages').mkdir(exist_ok=True)

        shutil.copy2(ROOT / 'tools' / 'zgw' / 'linux' / 'zgw_converter.py', app / 'zgw_converter.py')
        (app / 'VERSION').write_text((version or 'dev') + '\n', encoding='utf-8')
        lic = app / 'licenses'
        license_texts.copy_texts(lic, 'converter')
        for name in ('LICENSE.txt', 'lib/python3.14/LICENSE.txt'):
            if (py / name).is_file():
                shutil.copy2(py / name, lic / 'Python-LICENSE.txt')
                break
        license_texts.require_texts(app, 'converter')
        (app / 'AppRun').write_text(APPRUN, encoding='utf-8', newline='\n')
        (app / 'AppRun').chmod(0o755)
        (app / 'zgw-converter.desktop').write_text(DESKTOP, encoding='utf-8', newline='\n')
        write_icon(app / 'zgw-converter.png')
        (app / '.DirIcon').symlink_to('zgw-converter.png')

        check = subprocess.run([str(py / 'bin' / 'python3'), '-I', '-c',
                                'import tkinter, sys; sys.path.insert(0, sys.argv[1]); import zgw_converter; '
                                'print("python ok: Tk", tkinter.TkVersion)', str(app)],
                               capture_output=True, text=True,
                               env=dict(os.environ, PYTHONDONTWRITEBYTECODE='1'))
        print(check.stdout.strip() or check.stderr.strip())
        if check.returncode:
            sys.exit('the bundled Python cannot import tkinter or the converter')

        tool, runtime = fetch('appimagetool', cache), fetch('runtime', cache)
        tool.chmod(0o755)
        out.parent.mkdir(parents=True, exist_ok=True)
        env = dict(os.environ, ARCH='x86_64', APPIMAGE_EXTRACT_AND_RUN='1')
        subprocess.run([str(tool), '--no-appstream', '--runtime-file', str(runtime), str(app), str(out)],
                       env=env, check=True)
    print(f'{out}: {out.stat().st_size / (1 << 20):.1f} MiB')


def main():
    if not sys.platform.startswith('linux'):
        sys.exit('Build the AppImage on Linux (the release workflow does, on ubuntu-latest).')
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--out', type=Path, default=ROOT / 'build' / 'release' / 'ZGW-Converter-x86_64.AppImage')
    ap.add_argument('--version', default='')
    ap.add_argument('--cache', type=Path, default=ROOT / 'build' / 'zgw-appimage-dl')
    args = ap.parse_args()
    build(args.out.resolve(), args.version, args.cache)


if __name__ == '__main__':
    main()
