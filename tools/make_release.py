"""Assemble the Windows release folder and optional zip archives for TotK Recomp Setup.

    python tools/make_release.py --out build/release/TotK-Setup [--zip ...] [--update-zip ...]
    python tools/make_release.py --out build/release/TotK-Setup --prove [--cpu v3|v2]

Every third-party download is pinned by SHA-256 and cached under toolchain/release-dl/.
The assembled folder ships the web-based Setup (installer/core/) without Tcl/Tk, sv_ttk,
hactool, cryptography/cffi/pycparser, or vendored extraction scripts.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tarfile
import time
import urllib.error
import urllib.request
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import build_game  # noqa: E402
import build_tkmerge  # noqa: E402
import build_xlate  # noqa: E402
import check_content  # noqa: E402
import license_texts  # noqa: E402
import pgo  # noqa: E402
import release_manifest  # noqa: E402
import runtime_abi  # noqa: E402
import shader_list  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))
from installer.layout import KIT_ITEMS  # noqa: E402

MAIN_ROOT = (ROOT / 'build').resolve().parent
DL = MAIN_ROOT / 'toolchain' / 'release-dl'
WORK = MAIN_ROOT / 'toolchain' / 'release-work'
PGO_DIR = MAIN_ROOT / 'build' / 'pgo'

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
RUNTIME_SUFFIXES = {'.h', '.inc', '.ico'}
PROBES = ['--probe-kernel', '--probe-vkexec', '--probe-nvn-tex', '--probe-shader']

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


def sha256_file(path: Path | str) -> str:
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        while block := f.read(1 << 20):
            h.update(block)
    return h.hexdigest()


def fetch(name: str) -> Path:
    """Return the verified local path for a pinned download, fetching and resuming if needed."""
    url, expected = PINS[name]
    DL.mkdir(parents=True, exist_ok=True)
    fname = CACHE_NAMES.get(name) or Path(url.split('?')[0]).name.replace('%7E', '~')
    dest = DL / fname
    if dest.is_file():
        if sha256_file(dest) == expected:
            return dest
        print(f'{dest}: hash mismatch, re-downloading')
        dest.unlink()

    part = dest.with_name(dest.name + '.part')
    offset = part.stat().st_size if part.is_file() else 0
    print(f'download {url}' + (f' (from {offset})' if offset else ''))
    req = urllib.request.Request(url, headers={'Range': f'bytes={offset}-'} if offset else {})
    try:
        with urllib.request.urlopen(req) as resp:
            if offset and resp.status != 206:
                offset = 0
            with open(part, 'ab' if offset else 'wb') as out_f:
                shutil.copyfileobj(resp, out_f)
    except urllib.error.HTTPError as err:
        if err.code != 416:
            raise
    part.replace(dest)
    actual = sha256_file(dest)
    if actual != expected:
        dest.unlink()
        sys.exit(f'{dest}: sha256 {actual} != expected {expected}; removed')
    return dest


def unpack(name: str) -> Path:
    """Unpack a pinned archive under toolchain/release-work/<name>, keyed by its SHA-256."""
    target = WORK / name
    marker = target / '.unpacked'
    key = PINS[name][1]
    if marker.is_file() and marker.read_text(encoding='utf-8') == key:
        return target
    shutil.rmtree(target, ignore_errors=True)
    target.mkdir(parents=True)
    archive = fetch(name)
    if archive.suffix == '.zip':
        with zipfile.ZipFile(archive) as zf:
            zf.extractall(target)
    else:
        with tarfile.open(archive) as tf:
            tf.extractall(target, filter='data')
    marker.write_text(key, encoding='utf-8')
    return target


def copy_tree(src: Path, dst: Path, skip=lambda rel: False) -> None:
    for item in sorted(src.rglob('*')):
        rel = item.relative_to(src)
        if item.is_dir() or skip(rel.as_posix()):
            continue
        out_path = dst / rel
        out_path.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(item, out_path)


def clean_env(*path_dirs) -> dict[str, str]:
    sys_root = os.environ.get('SystemRoot', r'C:\Windows')
    allow = {
        'SYSTEMROOT', 'SYSTEMDRIVE', 'TEMP', 'TMP', 'USERPROFILE',
        'LOCALAPPDATA', 'APPDATA', 'COMSPEC', 'PATHEXT', 'NUMBER_OF_PROCESSORS',
    }
    env = {k: v for k, v in os.environ.items() if k.upper() in allow}
    env['PATH'] = os.pathsep.join([*(str(Path(d)) for d in path_dirs), rf'{sys_root}\System32', sys_root])
    return env


def run(cmd, **kw):
    print('+', ' '.join(str(x) for x in cmd), flush=True)
    return subprocess.run([str(x) for x in cmd], check=True, **kw)


def mib(num_bytes: int) -> str:
    return f'{num_bytes / (1 << 20):.1f} MiB'


def dir_size(path: Path) -> int:
    return sum(p.stat().st_size for p in Path(path).rglob('*') if p.is_file())


def version() -> str:
    res = subprocess.run(['git', '-C', str(ROOT), 'rev-parse', '--short', 'HEAD'], capture_output=True, text=True)
    if res.returncode or not res.stdout.strip():
        sys.exit('failed to determine git short commit')
    return (ROOT / 'VERSION').read_text(encoding='utf-8').strip() + '+' + res.stdout.strip()


def lifted_version() -> str:
    for tag in ('v121', 'v143'):
        if (MAIN_ROOT / 'generated' / tag / 'layout.json').is_file():
            return tag
    sys.exit('neither generated/v121 nor generated/v143 exists; extract and lift one game version first')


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


def build_llvm(out: Path) -> Path:
    src = unpack('llvm-mingw') / f'llvm-mingw-{LLVM_VERSION}-ucrt-x86_64'
    dst = out / 'llvm'

    def skip(rel: str) -> bool:
        head = rel.split('/', 1)[0]
        if head in LLVM_DROP_TOP:
            return True
        if head == 'bin':
            return rel.split('/', 1)[1] not in LLVM_KEEP_BIN
        if head == 'lib':
            if rel.startswith('lib/clang/') and '/include/' in rel:
                return False
            return not rel.endswith('/lib/windows/libclang_rt.builtins-x86_64.a')
        return Path(rel).suffix.lower() in LLVM_DROP_EXT or rel.startswith('include/ddk/')

    copy_tree(src, dst, skip)
    return dst


def check_helpers() -> None:
    xl_id = MAIN_ROOT / 'build' / 'xlate' / 'totk_xlate.id'
    have = xl_id.read_text(encoding='ascii').strip() if xl_id.is_file() else 'none'
    want = build_xlate.identity()
    if have != want:
        sys.exit(f'build/xlate is stale ({have[:16]} != {want[:16]}): run tools/build_xlate.py')

    tm_dir = MAIN_ROOT / 'build' / 'tkmerge'
    if (tm_dir / 'totk_tkmerge.exe').is_file() and (tm_dir / 'totk_tkmerge.id').is_file():
        have_tm = (tm_dir / 'totk_tkmerge.id').read_text(encoding='utf-8').strip()
        want_tm = build_tkmerge.compute_id(build_tkmerge.tksharp_pin())
        if have_tm != want_tm:
            sys.exit(f'build/tkmerge is stale ({have_tm[:16]} != {want_tm[:16]}): run tools/build_tkmerge.py')


def build_bin(out: Path) -> None:
    bin_dir = out / 'bin'
    bin_dir.mkdir(parents=True, exist_ok=True)
    for name in ('totk_xlate.exe', 'totk_xlate.id'):
        shutil.copy2(MAIN_ROOT / 'build' / 'xlate' / name, bin_dir / name)
    tm_dir = MAIN_ROOT / 'build' / 'tkmerge'
    if (tm_dir / 'totk_tkmerge.exe').is_file() and (tm_dir / 'totk_tkmerge.id').is_file():
        for name in ('totk_tkmerge.exe', 'totk_tkmerge.id'):
            shutil.copy2(tm_dir / name, bin_dir / name)
    sdl_dll = unpack('sdl3-dll') / 'SDL3.dll'
    if sha256_file(sdl_dll) != SDL3_DLL_SHA256:
        sys.exit(f'{sdl_dll}: unexpected SDL3.dll hash')
    shutil.copy2(sdl_dll, bin_dir / 'SDL3.dll')
    shutil.copy2(unpack('opus') / 'ucrt64' / 'bin' / 'libopus-0.dll', bin_dir / 'libopus-0.dll')
    shutil.copy2(unpack('ninja') / 'ninja.exe', bin_dir / 'totk_ninja.exe')


def build_deps(out: Path) -> None:
    deps = out / 'runtime' / 'deps'
    (deps / 'include').mkdir(parents=True, exist_ok=True)
    (deps / 'lib').mkdir(parents=True, exist_ok=True)

    sdl = unpack('sdl3-devel') / f'SDL3-{SDL_VERSION}' / 'x86_64-w64-mingw32'
    copy_tree(sdl / 'include', deps / 'include')
    shutil.copy2(sdl / 'lib' / 'libSDL3.dll.a', deps / 'lib')

    pkgs = (
        ('opus', ('opus',), ('libopus.dll.a',)),
        ('libvpx', ('vpx',), ('libvpx.a',)),
        ('vulkan-headers', ('vulkan', 'vk_video'), ()),
        ('vulkan-loader', (), ('libvulkan-1.dll.a',)),
        ('vma', ('vma',), ()),
    )
    for pkg, inc_dirs, libs in pkgs:
        base = unpack(pkg) / 'ucrt64'
        for sub in inc_dirs:
            copy_tree(base / 'include' / sub, deps / 'include' / sub)
        for lib in libs:
            shutil.copy2(base / 'lib' / lib, deps / 'lib')

    zstd_root = unpack('zstd') / 'ucrt64'
    for hdr in ('zstd.h', 'zstd_errors.h'):
        shutil.copy2(zstd_root / 'include' / hdr, deps / 'include')
    shutil.copy2(zstd_root / 'lib' / 'libzstd.a', deps / 'lib')


def runtime_lib(out: Path, llvm: Path, pgo_map: dict[str, Path]) -> None:
    tag = lifted_version()
    gen = MAIN_ROOT / 'generated' / tag
    rt = out / 'runtime'
    newest = sorted(pgo_map.items())[-1:]
    for cpu, lib_name in (('v3', 'libtotkrt.a'), ('v2', 'libtotkrt-v2.a')):
        work_dir = MAIN_ROOT / 'build' / 'release-check' / f'rtlib-{cpu}'
        run([
            sys.executable, ROOT / 'tools' / 'build_game.py',
            '--make-runtime-lib', '--toolchain', llvm, '--cpu', cpu,
            '--version', tag, '--deps', out / 'runtime' / 'deps',
            '--ninja', out / 'bin' / 'totk_ninja.exe',
            '--gen', gen, '--out', work_dir,
            *(['--pgo', newest[0][1]] if newest else []),
        ], env=clean_env(llvm / 'bin', out / 'bin'))
        shutil.copy2(work_dir / 'libtotkrt.a', rt / lib_name)

    shutil.copy2(ROOT / 'runtime' / 'tex_astc.c', rt / 'tex_astc.c')
    for path in sorted((ROOT / 'runtime').rglob('*')):
        if path.is_file() and path.suffix in RUNTIME_SUFFIXES:
            rel = path.relative_to(ROOT / 'runtime')
            if rel.parts[0] == 'deps':
                continue
            (rt / rel).parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(path, rt / rel)
    for name in sorted(build_game.INSTALL_SIDE):
        shutil.copy2(ROOT / 'runtime' / name, rt / name)
    runtime_abi.write_abi_files(ROOT / 'runtime', rt)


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


def build_launcher(out: Path, llvm: Path, release: str | None = None) -> None:
    """Compile TotK-Setup.exe from installer/core/start.c + start.rc using llvm."""
    work = MAIN_ROOT / 'build' / 'release-check' / 'launcher'
    work.mkdir(parents=True, exist_ok=True)
    (work / build_game.VERSION_HEADER).write_text(
        build_game.version_header(release or version()), encoding='ascii'
    )
    env = clean_env(llvm / 'bin')
    res_obj = work / 'start_rc.o'
    run([
        llvm / 'bin' / 'llvm-windres.exe',
        '-I', ROOT / 'runtime', '-I', work, '-O', 'coff',
        ROOT / 'installer' / 'core' / 'start.rc', '-o', res_obj,
    ], env=env)
    run([
        llvm / 'bin' / 'clang.exe',
        '-Os', '-municode', '-mwindows', '-Wall', '-Wl,-s',
        ROOT / 'installer' / 'core' / 'start.c', res_obj,
        '-o', out / 'TotK-Setup.exe',
    ], env=env)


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


def check_folder(out: Path) -> None:
    hits = []
    count = 0
    for item in sorted(out.rglob('*')):
        if item.is_file():
            count += 1
            for problem in check_content.problems_for(item, allow_large=True):
                hits.append(f'{item.relative_to(out)}: {problem}')
    if hits:
        sys.exit('game-derived content detected in release folder:\n' + '\n'.join(hits))
    print(f'check_content: {count} files, 0 hits')


def check_no_legacy(out: Path) -> None:
    present = [rel for rel in FORBIDDEN_WIN if (out / rel).exists()]
    if present:
        sys.exit('legacy components still present in release folder: ' + ', '.join(present))


def check_bundle(out: Path) -> None:
    check_no_legacy(out)
    env = clean_env(out / 'python')
    py = out / 'python' / 'python.exe'
    res = subprocess.run(
        [str(py), '-B', '-c',
         'import sys; from pathlib import Path; import installer.layout as L; '
         'lay = L.release_layout(Path(".")); '
         'm3, m2 = lay.missing("v3"), lay.missing("v2"); '
         'print("layout:", lay.release, "missing_v3:", m3, "missing_v2:", m2); '
         'sys.exit(1 if (m3 or m2) else 0)'],
        cwd=out, env=env, capture_output=True, text=True, timeout=60,
    )
    if res.returncode:
        sys.exit(f'layout check failed:\n{res.stdout}\n{res.stderr}')
    print(res.stdout.strip())

    chk = MAIN_ROOT / 'build' / 'release-check' / 'bundle'
    shutil.rmtree(chk, ignore_errors=True)
    res = subprocess.run(
        [str(py), '-B', '-m', 'installer.core.command', '--lang', 'en-US', '--dest', str(chk / 'install')],
        cwd=out, env=env, capture_output=True, text=True, timeout=120,
    )
    if res.returncode != 1 or not res.stdout.strip():
        sys.exit(f'command check failed: rc={res.returncode}\n{res.stdout[-1000:]}\n{res.stderr[-1000:]}')
    print('bundle check: installer.core.command ran and rejected missing inputs cleanly')

    res = subprocess.run(
        [str(py), '-B', '-m', 'installer.gui', '--selftest'],
        cwd=out, env=env, capture_output=True, text=True, timeout=120,
    )
    if res.returncode:
        sys.exit(f'window selftest failed (rc={res.returncode}):\n{res.stdout[-1000:]}\n{res.stderr[-1000:]}')
    print(res.stdout.strip())


def sizes(out: Path) -> None:
    rows = [(p.name, dir_size(p) if p.is_dir() else p.stat().st_size) for p in sorted(out.iterdir())]
    for name, total in rows:
        print(f'  {name:26} {mib(total):>12}')
    print(f'  {"total":26} {mib(sum(v for _, v in rows)):>12}')


def write_zip(out: Path, path: Path) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(path, 'w', zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
        for item in sorted(out.rglob('*')):
            if item.is_file():
                info = zipfile.ZipInfo((Path(out.name) / item.relative_to(out)).as_posix(), (1980, 1, 1, 0, 0, 0))
                info.compress_type = zipfile.ZIP_DEFLATED
                info.external_attr = 0o644 << 16
                zf.writestr(info, item.read_bytes(), compresslevel=6)
    print(f'{path}: {mib(path.stat().st_size)}')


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


def write_update_zip(out: Path, path: Path) -> None:
    out, path = Path(out), Path(path)
    manifest = release_manifest.load(out)
    if manifest is None:
        sys.exit(f'{out}: missing {release_manifest.NAME}')
    files = list(update_entries(out))
    expect = {
        rel: info for rel, info in manifest['files'].items()
        if any(rel == prefix or rel.startswith(prefix) for prefix in UPDATE_EXPECT)
    }
    record = {'format': 1, 'version': manifest['version'], 'expect': expect}
    path.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(path, 'w', zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
        for item in files:
            info = zipfile.ZipInfo(item.relative_to(out).as_posix(), (1980, 1, 1, 0, 0, 0))
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = 0o644 << 16
            zf.writestr(info, item.read_bytes(), compresslevel=6)
        meta = zipfile.ZipInfo('update-manifest.json', (1980, 1, 1, 0, 0, 0))
        meta.compress_type = zipfile.ZIP_DEFLATED
        meta.external_attr = 0o644 << 16
        zf.writestr(meta, json.dumps(record, indent=1, sort_keys=True) + '\n', compresslevel=6)
    print(f'{path}: {mib(path.stat().st_size)}, {len(files) + 1} files (update download)')


def prove(out: Path, cpu: str = 'v3') -> None:
    out = out.resolve()
    tag = lifted_version()
    gen = MAIN_ROOT / 'generated' / tag
    ext = MAIN_ROOT / 'build' / 'extracted' / tag
    chk = MAIN_ROOT / 'build' / 'release-check'
    env = clean_env(out / 'python', out / 'llvm' / 'bin', out / 'bin')
    pgo_file = out / 'data' / f'pgo-{tag}.profdata'
    t0 = time.time()
    run([
        out / 'python' / 'python.exe', out / 'tools' / 'build_game.py',
        '--toolchain', out / 'llvm', '--cpu', cpu,
        '--deps', out / 'runtime' / 'deps', '--runtime', out / 'runtime',
        '--runtime-lib', out / 'runtime' / ('libtotkrt-v2.a' if cpu == 'v2' else 'libtotkrt.a'),
        '--ninja', out / 'bin' / 'totk_ninja.exe',
        '--version', tag, '--gen', gen, '--out', chk,
        '--exefs', ext / 'exefs', '--romfs', ext / 'romfs', '--profile', chk / 'profile',
        *(['--pgo', pgo_file] if pgo_file.is_file() else []),
    ], env=env)
    print(f'prove: compiled in {time.time() - t0:.0f} s')
    for dll in ('SDL3.dll', 'libopus-0.dll'):
        shutil.copy2(out / 'bin' / dll, chk / dll)
    failed = []
    for probe in PROBES:
        res = subprocess.run([str(chk / 'totk.exe'), probe], cwd=chk, env=clean_env(chk),
                             capture_output=True, text=True, timeout=900)
        tail = (res.stdout.strip().splitlines() or res.stderr.strip().splitlines() or [''])[-1]
        print(f'{probe}: exit {res.returncode}: {tail}')
        if res.returncode:
            failed.append(probe)
    if failed:
        sys.exit(f'probes failed: {failed}')


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--out', type=Path, required=True, help='output release folder (replaced)')
    ap.add_argument('--zip', type=Path, help='write full release zip')
    ap.add_argument('--update-zip', type=Path, help='write small update zip')
    ap.add_argument('--prove', action='store_true', help='compile and probe an existing release folder')
    ap.add_argument('--cpu', choices=('v2', 'v3'), default='v3', help='CPU target for --prove')
    args = ap.parse_args(argv)

    out = args.out.resolve()
    if args.prove:
        prove(out, args.cpu)
        return 0

    check_helpers()
    if out.exists():
        shutil.rmtree(out)
    out.mkdir(parents=True)

    build_python(out)
    llvm = build_llvm(out)
    build_bin(out)
    build_deps(out)
    pgo_map = profiles()
    runtime_lib(out, llvm, pgo_map)
    build_sources(out, pgo_map)
    copy_astcenc(out)
    write_recomplauncher(out)
    build_launcher(out, llvm)
    collect_licenses(out)
    license_texts.require_texts(out, 'windows')
    release_manifest.write_manifest(out, KIT_ITEMS, (out / 'VERSION').read_text(encoding='utf-8').strip())
    check_folder(out)
    check_bundle(out)
    sizes(out)
    if args.zip:
        write_zip(out, args.zip.resolve())
    if args.update_zip:
        write_update_zip(out, args.update_zip.resolve())
    return 0


if __name__ == '__main__':
    sys.exit(main())
