"""Puts the unpacked Windows release of Setup together, and packs it.

    python tools/make_release.py --out build/release/TotK-Setup [--zip FILE] [--update-zip FILE]
    python tools/make_release.py --out build/release/TotK-Setup --prove [--cpu v3|v2]

Every download is pinned by its SHA-256 (PINS) and kept under toolchain/. The folder has what Setup needs on a PC without
any tools: Python, clang, Ninja, the libraries, the compiled runtime and the sources of ours that each installation
builds. --prove builds a game with an existing folder and runs its probes. What Linux shares with this is in release_common.py.
"""
from __future__ import annotations

import argparse
import json
import os
import shutil
import subprocess
import sys
import tarfile
import zipfile
from pathlib import Path

TOOLS = Path(__file__).resolve().parent
sys.path[:0] = [str(TOOLS), str(TOOLS.parent)]
import build_game  # noqa: E402
import build_tkmerge  # noqa: E402
import build_xlate  # noqa: E402
import license_texts  # noqa: E402
import pgo  # noqa: E402
import release_manifest  # noqa: E402
import shader_list  # noqa: E402
from installer.layout import KIT_ITEMS  # noqa: E402
from release_common import MAIN_ROOT, ROOT, Downloads, Package, copy_files, copy_tree, mib, run, sha256_file  # noqa: E402

WORK = MAIN_ROOT / 'toolchain/release-work'
CHECK = MAIN_ROOT / 'build/release-check'
PGO_DIR = MAIN_ROOT / 'build/pgo'

MSYS2_BASE = 'https://repo.msys2.org/mingw/ucrt64/'
SDL_VERSION = '3.4.22'
LLVM_VERSION = '20261020'
MNG_COMMIT = 'b75be8cfa704df3701e86130c8ced268e79d6b11'

PINS: dict[str, tuple[str, str]] = {
    'python-embed': (
        'https://www.python.org/ftp/python/3.14.9/python-3.14.9-embed-amd64.zip',
        '3c01d7cfc666f746a6f064f60fb2156ab0ec464d3d738ab796371a46a9bb24a2',
    ),
    'llvm-mingw': (
        f'https://github.com/mstorsjo/llvm-mingw/releases/download/{LLVM_VERSION}/'
        f'llvm-mingw-{LLVM_VERSION}-ucrt-x86_64.zip',
        'fd5462b7f5d93b2ff981fcd3f9c7e427e47f3203c64ea91c27bcc444eebd74cd',
    ),
    'sdl3-dll': (
        f'https://github.com/libsdl-org/SDL/releases/download/release-{SDL_VERSION}/SDL3-{SDL_VERSION}-win32-x64.zip',
        '274a51d063f1e66dc4a529af80e52e5f9de382be3f045b84f0560d76b277f417',
    ),
    'sdl3-devel': (
        f'https://github.com/libsdl-org/SDL/releases/download/release-{SDL_VERSION}/SDL3-devel-{SDL_VERSION}-mingw.tar.gz',
        'ae41d22d9ce52214e9d691415caaa1205d9e3eedd0a903a87b0202dba73975c0',
    ),
    'ninja': (
        'https://github.com/ninja-build/ninja/releases/download/v1.13.2/ninja-win.zip',
        '07fc8261b42b20e71d1720b39068c2e14ffcee6396b76fb7a795fb460b78dc65',
    ),
    'opus': (
        MSYS2_BASE + 'mingw-w64-ucrt-x86_64-opus-1.6.1-2-any.pkg.tar.zst',
        'bb114bcf26225f50f874497ebfd6b8224fff2a20bda3f8ee45cd07ce5f02657b',
    ),
    'libvpx': (
        MSYS2_BASE + 'mingw-w64-ucrt-x86_64-libvpx-1.17.0-1-any.pkg.tar.zst',
        '8ff6919dbb88ea26ce28d22fd81d6f0d6e200cf56a4dd81ffc2d33124fe98024',
    ),
    'libvpx-src': (
        'https://github.com/webmproject/libvpx/archive/refs/tags/v1.17.0.tar.gz',
        '1020f184046187baa2985dbde38e0691f49c44088bca7a1842b0236c6081dc0a',
    ),
    'vulkan-headers': (
        MSYS2_BASE + 'mingw-w64-ucrt-x86_64-vulkan-headers-1~1.4.363.0-1-any.pkg.tar.zst',
        'be602b2657cace531316e78b1eda4087e8f7f84ebb877f08fba198a2db06406a',
    ),
    'vulkan-loader': (
        MSYS2_BASE + 'mingw-w64-ucrt-x86_64-vulkan-loader-1~1.4.363.0-1-any.pkg.tar.zst',
        '065076fe13d39ab97eea4740596426d5ae741b5044e48e1c9495d04835c92dbe',
    ),
    'vma': (
        MSYS2_BASE + 'mingw-w64-ucrt-x86_64-vulkan-memory-allocator-3.4.0-1-any.pkg.tar.zst',
        '44c81162337915afecda3185f66fd98268a54454580b2717080c9dfef57fe781',
    ),
    'zstd': (
        MSYS2_BASE + 'mingw-w64-ucrt-x86_64-zstd-1.5.7-2-any.pkg.tar.zst',
        'dbdb8427280046a2b41697780aa4c52983b708082b0da4755951dc3bea96ca89',
    ),
    'astcenc': (
        'https://github.com/ARM-software/astc-encoder/releases/download/5.7.1/astcenc-5.7.1-windows-x64.zip',
        '117ed7cc2b0cc4f3d5774eaa1bde3a2ba75695c2f490e84e4a08d1726c963db8',
    ),
    'astcenc-src': (
        'https://github.com/ARM-software/astc-encoder/archive/refs/tags/5.7.1.tar.gz',
        '37ff3928c4c156fb3ac0d1adb5df144ff9c5cdbc8a8e1ffeb20229cc7f35c767',
    ),
    'pillow-win': (
        'https://files.pythonhosted.org/packages/50/e2/7ad17747517e4c813dca78257d6bb593466f8231baf1384bc98d92745edb/'
        'pillow-13.0.0-cp314-cp314-win_amd64.whl',
        'f7cbb7a64e7ec664775195e4f81923bc8a93d9451b963f844e59118f63147a7a',
    ),
}

SDL3_DLL_SHA256 = '6cffcf8abea2d0368ac7685e1e9bdf02a4f8d02bc33f623801f5898de70c9aa1'
CACHE_NAMES = {
    'libvpx-src': 'libvpx-1.17.0.tar.gz',
    'astcenc-src': 'astc-encoder-5.7.1.tar.gz',
}

LLVM_KEEP_BIN = {
    'clang.exe', 'clang++.exe', 'clang-23.exe', 'ld.lld.exe', 'llvm-ar.exe', 'llvm-ranlib.exe',
    'llvm-nm.exe', 'llvm-objdump.exe', 'llvm-objcopy.exe', 'llvm-strip.exe', 'llvm-readobj.exe',
    'llvm-dlltool.exe', 'llvm-rc.exe', 'llvm-cvtres.exe', 'llvm-windres.exe', 'llvm-wrapper.exe',
    'mingw32-common.cfg', 'x86_64-w64-windows-gnu.cfg', 'x86_64-pc-windows-gnu.cfg',
    'x86_64-w64-mingw32-clang.exe', 'x86_64-w64-mingw32-clang++.exe',
    'libLLVM-23.dll', 'libclang-cpp.dll', 'libc++.dll', 'libunwind.dll', 'libwinpthread-1.dll', 'libffi-8.dll',
}
LLVM_DROP_TOP = {'aarch64-w64-mingw32', 'armv7-w64-mingw32', 'i686-w64-mingw32', 'busybox', 'python', 'share'}
LLVM_DROP_EXT = {'.idl', '.tlb'}

TOOLS_FILES = [
    'build_game.py', 'build_file.py', 'build_kit.py', 'build_objects.py', 'build_parts.py', 'build_shaders.py',
    'button_icons.py', 'cheats.py', 'check_content.py', 'check_isa.py',
    'color_looks.py', 'exefs_patches.py', 'exefs_plugins.py', 'extract.py', 'fast_quick_menu.py',
    'ground_bands.py', 'hostmem.py', 'imgops.py', 'import_ptbr.py', 'make_romfs_patches.py', 'matl_index.py',
    'modcode.py', 'plugin_code.py', 'plugin_hooks.py', 'plugin_record.py',
    'pack_shader_cache.py', 'prepare_shaders.py', 'release_manifest.py', 'romfs_index.py', 'runtime_abi.py',
    'shader_census.py', 'shader_list.py', 'txtg.py', 'ultrawide_layout.py',
    'zgw_eyes.py', 'zgw_face.py', 'zgw_matmaps.py', 'zgw_outfit_maps.py', 'zgw_skin.py',
]
TOOLS_DIRS = ['data']

FORBIDDEN_WIN = (
    'bin/hactool.exe',
    'python/_tkinter.pyd',
    'python/tcl90.dll',
    'python/tcl9tk90.dll',
    'python/tkinter',
    'python/tcl',
    'installer/vendor/sv_ttk',
    'python/Lib/site-packages/cryptography',
    'python/Lib/site-packages/cffi',
    'python/Lib/site-packages/pycparser',
)

RECOMPLAUNCHER_MISSING_PYTHON = 4
RECOMPLAUNCHER_CMD = (
    '@echo off\n'
    'if not exist "%~dp0python\\python.exe" (\n'
    '  echo This folder is missing python\\python.exe; unpack the full release archive.\n'
    '  echo Download SLOPPY-ADDITIONS-{version}-windows.zip from the release page.\n'
    '  exit /b {missing}\n'
    ')\n'
    '"%~dp0python\\python.exe" -m installer.core.command %*\n'
    'exit /b %errorlevel%\n'
)

UPDATE_EXPECT = ('python/', 'llvm/', 'runtime/deps/', 'bin/SDL3.dll', 'bin/libopus-0.dll')

DOWNLOADS = Downloads(PINS, MAIN_ROOT / 'toolchain/release-dl', WORK, CACHE_NAMES)
fetch, unpack = DOWNLOADS.fetch, DOWNLOADS.unpack


def clean_env(*folders):
    """The environment of a PC without tools: Windows itself, and folders in front of it on PATH."""
    windows = os.environ.get('SystemRoot', r'C:\Windows')
    kept = 'SYSTEMROOT SYSTEMDRIVE TEMP TMP USERPROFILE LOCALAPPDATA APPDATA COMSPEC PATHEXT NUMBER_OF_PROCESSORS'.split()
    path = os.pathsep.join([*map(str, folders), rf'{windows}\System32', windows])
    return {name: value for name, value in os.environ.items() if name.upper() in kept} | {'PATH': path}


def package(out):
    return Package(out, CHECK, python='python/python.exe', ninja='bin/totk_ninja.exe', game='totk.exe',
                   libraries=('SDL3.dll', 'libopus-0.dll'), env=clean_env(out / 'llvm/bin', out / 'bin', out / 'python'),
                   python_options=('-B',), start_in=out, python_env=clean_env(out / 'python'))


def version() -> str:
    res = subprocess.run(['git', '-C', str(ROOT), 'rev-parse', '--short', 'HEAD'], capture_output=True, text=True)
    if res.returncode or not res.stdout.strip():
        sys.exit('failed to determine git short commit')
    return (ROOT / 'VERSION').read_text(encoding='utf-8').strip() + '+' + res.stdout.strip()


def profiles() -> dict[str, Path]:
    recomp_tree = subprocess.run(['git', '-C', str(ROOT), 'rev-parse', 'HEAD:recomp'],
                                 capture_output=True, text=True).stdout.strip()
    recomp_dirty = subprocess.run(['git', '-C', str(ROOT), 'status', '--porcelain', '--', 'recomp'],
                                  capture_output=True, text=True).stdout.strip()
    found: dict[str, Path] = {}
    for prof in sorted(PGO_DIR.glob('pgo-*.profdata')):
        meta_path = prof.with_suffix('.json')
        meta = json.loads(meta_path.read_text(encoding='utf-8')) if meta_path.is_file() else {}
        if meta.get('recomp_tree') != recomp_tree or recomp_dirty:
            print(f'make_release: warning: {prof.name} trained on another recomp tree', file=sys.stderr)
        stale = pgo.stale_headers(meta, ROOT)
        if stale is None:
            print(f'make_release: warning: {prof.name} lacks header digests', file=sys.stderr)
        elif stale:
            print(f'make_release: warning: {prof.name} stale headers: {", ".join(stale)}', file=sys.stderr)
        found[prof.stem.removeprefix('pgo-')] = prof
    if not found:
        print(f'make_release: no PGO profiles in {PGO_DIR}; game builds will use -O1', file=sys.stderr)
    return found


def build_python(out: Path) -> None:
    """Unpack embeddable CPython 3.14 and install non-crypto runtime dependencies (no Tcl/Tk)."""
    py_dir = out / 'python'
    with zipfile.ZipFile(fetch('python-embed')) as zf:
        zf.extractall(py_dir)
    (py_dir / 'python314._pth').write_text(
        'python314.zip\n.\nLib/site-packages\n..\n../tools\n../recomp\n',
        encoding='utf-8',
    )
    env = dict(os.environ, UV_CACHE_DIR=str(MAIN_ROOT / 'toolchain' / 'uv-cache'))
    run([
        'uv', 'pip', 'install',
        '--target', py_dir / 'Lib' / 'site-packages',
        '--python', sys.executable,
        '--python-platform', 'windows',
        '--python-version', '3.14',
        '--only-binary', ':all:',
        '-r', ROOT / 'tools' / 'requirements-installer.txt',
    ], env=env)
    shutil.rmtree(py_dir / 'Lib' / 'site-packages' / 'bin', ignore_errors=True)
    res = subprocess.run(
        [str(py_dir / 'python.exe'), '-I', '-c',
         'import numpy, lz4.block, fontTools.ttLib, PIL; print("python ok: numpy", numpy.__version__)'],
        env=clean_env(py_dir), capture_output=True, text=True,
    )
    if res.returncode:
        sys.exit('bundled python self-check failed:\n' + res.stderr)
    print(res.stdout.strip())


def llvm_keeps(name):
    """Whether the file name of the llvm-mingw archive goes along: the compiler for 64-bit Windows and what it reads."""
    top, _, rest = name.partition('/')
    if top == 'bin':
        return rest in LLVM_KEEP_BIN
    if top == 'lib':   # clang's own headers, and of its libraries the one with the helper functions
        return (rest.startswith('clang/') and '/include/' in rest) or name.endswith('/lib/windows/libclang_rt.builtins-x86_64.a')
    return top not in LLVM_DROP_TOP and not name.startswith('include/ddk/') and Path(name).suffix.lower() not in LLVM_DROP_EXT


def build_llvm(out):
    copy_tree(unpack('llvm-mingw') / f'llvm-mingw-{LLVM_VERSION}-ucrt-x86_64', out / 'llvm', lambda name: not llvm_keeps(name))
    return out / 'llvm'


def our_programs():
    """The two helpers that are built apart, as {file: its name}. One of older sources stops the release; totk_tkmerge may be absent."""
    found = {}
    for folder, name, wanted, needed in (('xlate', 'totk_xlate', build_xlate.identity, True),
                                         ('tkmerge', 'totk_tkmerge', lambda: build_tkmerge.compute_id(build_tkmerge.tksharp_pin()), False)):
        files = [MAIN_ROOT / 'build' / folder / f'{name}{end}' for end in ('.exe', '.id')]
        if not needed and not all(file.is_file() for file in files):
            continue
        have, wanted = files[1].read_text(encoding='utf-8').strip() if files[1].is_file() else 'none', wanted()
        if have != wanted:
            sys.exit(f'build/{folder} is stale ({have[:16]} != {wanted[:16]}): run tools/build_{folder}.py')
        found |= {file: file.name for file in files}
    return found


def build_bin(out):
    sdl = unpack('sdl3-dll') / 'SDL3.dll'
    if sha256_file(sdl) != SDL3_DLL_SHA256:
        sys.exit(f'{sdl}: unexpected SDL3.dll hash')
    copy_files([*our_programs().items(), (sdl, 'SDL3.dll'), (unpack('opus') / 'ucrt64/bin/libopus-0.dll', 'libopus-0.dll'),
                (unpack('ninja') / 'ninja.exe', 'totk_ninja.exe')], out / 'bin')


# What the link of a game takes from each MSYS2 package: folders and files of include/, files of lib/
DEPENDENCIES = {
    'opus': (['opus'], ['libopus.dll.a']),
    'libvpx': (['vpx'], ['libvpx.a']),
    'vulkan-headers': (['vulkan', 'vk_video'], []),
    'vulkan-loader': ([], ['libvulkan-1.dll.a']),
    'vma': (['vma'], []),
    'zstd': (['zstd.h', 'zstd_errors.h'], ['libzstd.a']),
}


def build_deps(out):
    include, lib = out / 'runtime/deps/include', out / 'runtime/deps/lib'
    sdl = unpack('sdl3-devel') / f'SDL3-{SDL_VERSION}/x86_64-w64-mingw32'
    copy_tree(sdl / 'include', include)
    copy_files([(sdl / 'lib/libSDL3.dll.a', 'libSDL3.dll.a')], lib)
    for name, (headers, libraries) in DEPENDENCIES.items():
        root = unpack(name) / 'ucrt64'
        copy_files([(root / 'lib' / file, file) for file in libraries], lib)
        for header in headers:
            source = root / 'include' / header
            if source.is_dir():
                copy_tree(source, include / header)
            else:
                copy_files([(source, header)], include)


def copy_astcenc(out: Path) -> None:
    dst = out / 'tools' / 'astcenc'
    dst.mkdir(parents=True, exist_ok=True)
    for exe in ('astcenc-avx2.exe', 'astcenc-sse2.exe'):
        shutil.copy2(unpack('astcenc') / 'bin' / exe, dst / exe)


def build_sources(out: Path, pgo_map: dict[str, Path]) -> None:
    copy_tree(ROOT / 'recomp', out / 'recomp',
              lambda r: not r.endswith(('.py', '.txt', '.pchtxt')) or '__pycache__' in r)
    (out / 'tools').mkdir(exist_ok=True)
    for name in TOOLS_FILES:
        shutil.copy2(ROOT / 'tools' / name, out / 'tools' / name)
    for sub in TOOLS_DIRS:
        copy_tree(ROOT / 'tools' / sub, out / 'tools' / sub,
                  lambda r: '__pycache__' in r or r.endswith('.md'))

    (out / 'data').mkdir(exist_ok=True)
    (out / 'data' / 'shader_list.tsv').write_text(
        shader_list.history(MAIN_ROOT / 'refs' / 'MacNativeGames', MNG_COMMIT),
        encoding='utf-8', newline='\n',
    )
    for prof in pgo_map.values():
        for item in (prof, prof.with_suffix('.json')):
            if item.is_file():
                shutil.copy2(item, out / 'data' / item.name)

    copy_tree(ROOT / 'installer', out / 'installer',
              lambda r: '__pycache__' in r or r in ('core/start.c', 'core/start.rc', 'core/AppRun'))
    shutil.copy2(ROOT / 'totk.ini.example', out / 'totk.ini.example')
    shutil.copy2(ROOT / 'THIRD_PARTY_NOTICES.md', out / 'THIRD_PARTY_NOTICES.md')
    shutil.copy2(ROOT / 'LICENSE', out / 'LICENSE')
    (out / 'VERSION').write_text(version() + '\n', encoding='utf-8')


def write_recomplauncher(out: Path) -> None:
    shutil.copy2(ROOT / 'recomplauncher.json', out / 'recomplauncher.json')
    rel = (ROOT / 'VERSION').read_text(encoding='utf-8').strip()
    body = RECOMPLAUNCHER_CMD.format(version=rel, missing=RECOMPLAUNCHER_MISSING_PYTHON)
    (out / 'recomplauncher.cmd').write_text(body, encoding='ascii', newline='\r\n')


def build_launcher(out, llvm, release=None):
    """TotK-Setup.exe from installer/core/start.c, with the icon and the version."""
    work, source = CHECK / 'launcher', ROOT / 'installer/core'
    work.mkdir(parents=True, exist_ok=True)
    (work / build_game.VERSION_HEADER).write_text(build_game.version_header(release or version()), encoding='ascii')
    env, resources = clean_env(llvm / 'bin'), work / 'start_rc.o'
    run([llvm / 'bin/llvm-windres.exe', '-I', ROOT / 'runtime', '-I', work, '-O', 'coff', source / 'start.rc', '-o', resources], env=env)
    run([llvm / 'bin/clang.exe', '-Os', '-municode', '-mwindows', '-Wall', '-Wl,-s', source / 'start.c', resources,
         '-o', out / 'TotK-Setup.exe'], env=env)


def collect_licenses(out: Path) -> None:
    lic = out / 'licenses'
    lic.mkdir(parents=True, exist_ok=True)
    license_texts.copy_texts(lic, 'windows')
    pairs = (
        (unpack('opus') / 'ucrt64' / 'share' / 'licenses' / 'opus' / 'COPYING', 'opus-COPYING.txt'),
        (unpack('vulkan-headers') / 'ucrt64' / 'share' / 'licenses' / 'vulkan-headers' / 'LICENSE',
         'vulkan-headers-LICENSE.txt'),
        (unpack('vulkan-loader') / 'ucrt64' / 'share' / 'licenses' / 'vulkan-loader' / 'LICENSE',
         'vulkan-loader-LICENSE.txt'),
        (unpack('vma') / 'ucrt64' / 'share' / 'licenses' / 'VulkanMemoryAllocator' / 'LICENSE',
         'vulkan-memory-allocator-LICENSE.txt'),
        (unpack('sdl3-dll') / 'LICENSE.txt', 'SDL3-LICENSE.txt'),
        (unpack('zstd') / 'ucrt64' / 'share' / 'licenses' / 'zstd' / 'LICENSE', 'zstd-LICENSE.txt'),
        (ROOT / 'runtime' / 'shaders' / 'ffx' / 'LICENSE.txt', 'FidelityFX-FSR-LICENSE.txt'),
        (ROOT / 'runtime' / 'third_party' / 'FidelityFX' / 'LICENSE.txt', 'FidelityFX-SDK-LICENSE.txt'),
        (MAIN_ROOT / 'refs' / 'MacNativeGames' / 'LICENSE', 'MacNativeGames-LICENSE.txt'),
        (out / 'llvm' / 'LICENSE.TXT', 'llvm-mingw-LICENSE.txt'),
    )
    for src, dst_name in pairs:
        shutil.copy2(src, lic / dst_name)
    with tarfile.open(fetch('libvpx-src')) as tf:
        for member, dst_name in (('libvpx-1.17.0/LICENSE', 'libvpx-LICENSE.txt'),
                                 ('libvpx-1.17.0/PATENTS', 'libvpx-PATENTS.txt')):
            (lic / dst_name).write_bytes(tf.extractfile(member).read())
    with tarfile.open(fetch('astcenc-src')) as tf:
        (lic / 'astcenc-LICENSE.txt').write_bytes(tf.extractfile('astc-encoder-5.7.1/LICENSE.txt').read())


def check_no_legacy(out: Path) -> None:
    present = [rel for rel in FORBIDDEN_WIN if (out / rel).exists()]
    if present:
        sys.exit('legacy components still present in release folder: ' + ', '.join(present))


class Zip:
    """A zip file whose bytes only depend on what goes in: all files have the oldest date a zip can have, which also is
    what tools/build_game.py knows a release by."""

    def __init__(self, path):
        path.parent.mkdir(parents=True, exist_ok=True)
        self.path, self.file, self.count = path, zipfile.ZipFile(path, 'w', zipfile.ZIP_DEFLATED, compresslevel=6), 0

    def add(self, name, data):
        entry = zipfile.ZipInfo(name, (1980, 1, 1, 0, 0, 0))
        entry.compress_type, entry.external_attr = zipfile.ZIP_DEFLATED, 0o644 << 16
        self.file.writestr(entry, data, compresslevel=6)
        self.count += 1

    def close(self):
        self.file.close()
        return f'{self.path}: {mib(self.path.stat().st_size)}'


def write_zip(out, path):
    packed = Zip(path)
    for file in sorted(out.rglob('*')):
        if file.is_file():
            packed.add(f'{out.name}/{file.relative_to(out).as_posix()}', file.read_bytes())
    print(packed.close())


def update_entries(out: Path):
    root = Path(out)
    for name in ('VERSION', 'totk.ini.example', 'THIRD_PARTY_NOTICES.md', 'LICENSE',
                 'TotK-Setup.exe', release_manifest.NAME):
        if (root / name).is_file():
            yield root / name
    for folder in ('installer', 'recomp', 'tools', 'licenses'):
        base = root / folder
        if base.is_dir():
            for item in sorted(base.rglob('*')):
                if item.is_file() and '__pycache__' not in item.parts:
                    yield item
    rt = root / 'runtime'
    if rt.is_dir():
        for item in sorted(rt.rglob('*')):
            if item.is_file() and 'deps' not in item.relative_to(rt).parts:
                yield item
    for rel in ('data/shader_list.tsv', 'bin/totk_xlate.exe', 'bin/totk_xlate.id',
                'bin/totk_tkmerge.exe', 'bin/totk_tkmerge.id', 'bin/totk_ninja.exe',
                'bin/totk-coop-server.exe'):
        if (root / rel).is_file():
            yield root / rel


def write_update_zip(out, path):
    """The small download for an update within the game: update_entries, and in update-manifest.json what it counts on
    finding in the installed release (UPDATE_EXPECT)."""
    out = Path(out)
    manifest = release_manifest.load(out)
    if manifest is None:
        sys.exit(f'{out}: missing {release_manifest.NAME}')
    record = {'format': 1, 'version': manifest['version'],
              'expect': {name: info for name, info in manifest['files'].items() if name.startswith(UPDATE_EXPECT)}}
    packed = Zip(Path(path))
    for file in update_entries(out):
        packed.add(file.relative_to(out).as_posix(), file.read_bytes())
    packed.add('update-manifest.json', json.dumps(record, indent=1, sort_keys=True) + '\n')
    print(f'{packed.close()}, {packed.count} files (update download)')


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--out', type=Path, required=True, help='output release folder (replaced)')
    parser.add_argument('--zip', type=Path, help='write full release zip')
    parser.add_argument('--update-zip', type=Path, help='write small update zip')
    parser.add_argument('--prove', action='store_true', help='compile and probe an existing release folder')
    parser.add_argument('--cpu', choices=('v2', 'v3'), default='v3', help='CPU target for --prove')
    a = parser.parse_args(argv)
    out = a.out.resolve()
    release = package(out)
    if a.prove:
        release.prove(CHECK, a.cpu, run_env=clean_env(CHECK))
        return 0

    our_programs()   # out of date ones should stop it before the long part
    release.start_anew()
    build_python(out)
    llvm = build_llvm(out)
    build_bin(out)
    build_deps(out)
    trained = profiles()
    release.build_runtime(llvm, trained)
    build_sources(out, trained)
    copy_astcenc(out)
    write_recomplauncher(out)
    build_launcher(out, llvm)
    collect_licenses(out)
    license_texts.require_texts(out, 'windows')
    release_manifest.write_manifest(out, KIT_ITEMS, (out / 'VERSION').read_text(encoding='utf-8').strip())
    release.check_content()
    check_no_legacy(out)
    release.check_setup()
    release.print_sizes()
    if a.zip:
        write_zip(out, a.zip.resolve())
    if a.update_zip:
        write_update_zip(out, a.update_zip.resolve())
    return 0


if __name__ == '__main__':
    sys.exit(main())
