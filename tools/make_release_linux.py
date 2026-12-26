"""Puts the Linux release of Setup together, and packs it as an AppImage.

    python tools/make_release_linux.py --out build/release/TotK-Setup-linux [--appimage FILE] [--no-pgo]
    python tools/make_release_linux.py --out build/release/TotK-Setup-linux --prove [--cpu v3|v2]

The Linux sibling of tools/make_release.py, whose sources, licences and checks it uses. Every installation compiles the game
against the system files of the Steam Runtime 3 ("sniper", glibc 2.31), of which the release carries the used ones in
llvm/sysroot. So a game starts on every Linux that is not older than that, whatever the player has installed.
"""
from __future__ import annotations

import argparse
import os
import re
import shutil
import subprocess
import sys
import tarfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import build_game  # noqa: E402
import build_kit  # noqa: E402
import license_texts  # noqa: E402
import make_custom_setup  # noqa: E402
import make_release as windows  # noqa: E402
from release_common import (MAIN_ROOT, PROBES, ROOT, Downloads, Package, copy_files, dir_size, glibc_needed, mib, programs,  # noqa: E402
                            run)

WORK = windows.WORK
CHECK = MAIN_ROOT / 'build/release-linux-check'

LLVM_VERSION = '23.1.4'
LLVM_MAJOR = LLVM_VERSION.split('.')[0]
SNIPER_TAG = '3.0.20261021.266025'
SNIPER_URL = 'https://repo.steampowered.com/steamrt-images-sniper/snapshots'

PINS: dict[str, tuple[str, str]] = {
    'llvm-linux': (
        f'https://github.com/llvm/llvm-project/releases/download/llvmorg-{LLVM_VERSION}/'
        f'LLVM-{LLVM_VERSION}-Linux-X64.tar.xz',
        '25d814fda50d5fb0084b42be09605d8b1595d49d5e2e03a3345d7e112ff6f9f3',
    ),
    'llvm-license': (
        f'https://raw.githubusercontent.com/llvm/llvm-project/llvmorg-{LLVM_VERSION}/llvm/LICENSE.TXT',
        '8d85c1057d742e597985c7d4e6320b015a9139385cff4cbae06ffc0ebe89afee',
    ),
    'sniper-sdk': (
        f'{SNIPER_URL}/{SNIPER_TAG}/com.valvesoftware.SteamRuntime.Sdk-amd64%2Ci386-sniper-sysroot.tar.gz',
        '8f71947035f97925a311b2ed753f22efcf2f13d6f1631945b8e537f8903ce2cf',
    ),
    'python-linux': (
        'https://github.com/astral-sh/python-build-standalone/releases/download/20261026/'
        'cpython-3.14.10%2B20261026-x86_64-unknown-linux-gnu-install_only.tar.gz',
        '1b38024924eb7f4cf0cab45d7b871d1f1991354190fccd2625ac7529a43786e2',
    ),
    'ninja-linux': (
        'https://github.com/ninja-build/ninja/releases/download/v1.13.2/ninja-linux.zip',
        '5749cbc4e668273514150a80e387a957f933c6ed3f5f11e03fb30955e2bbead6',
    ),
    'zstd-src': (
        'https://github.com/facebook/zstd/releases/download/v1.5.7/zstd-1.5.7.tar.gz',
        'eb33e51f49a15e023950cd7825ca74a4a2b43db8354825ac24fc1b7ee09e6fa3',
    ),
    'vulkan-headers-src': (
        'https://github.com/KhronosGroup/Vulkan-Headers/archive/refs/tags/v1.4.363.tar.gz',
        'cbaf687d3c59b9666fe080e7f8396b6b4f4d344a768ee6b337c59852f4526b68',
    ),
    'vma-header': build_kit.VMA_FETCH,
    'appimagetool': (
        'https://github.com/AppImage/appimagetool/releases/download/1.9.1/appimagetool-x86_64.AppImage',
        'ed4ce84f0d9caff66f50bcca6ff6f35aae54ce8135408b3fa33abfc3cb384eb0',
    ),
    'appimage-runtime': (
        'https://github.com/AppImage/type2-runtime/releases/download/20251108/runtime-x86_64',
        '2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d',
    ),
}
DOWNLOADS = Downloads(windows.PINS | PINS, windows.DOWNLOADS.folder, WORK, windows.CACHE_NAMES)

LLVM_MEMBERS = [
    f'bin/clang-{LLVM_MAJOR}', 'bin/clang', 'bin/clang++', 'bin/lld', 'bin/ld.lld',
    'bin/llvm-ar', 'bin/llvm-ranlib', 'bin/llvm-objcopy', 'bin/llvm-strip',
    f'lib/clang/{LLVM_MAJOR}/include',
]
SNIPER_MEMBERS = [
    'usr/include', 'usr/share/pkgconfig', 'usr/lib/x86_64-linux-gnu', 'usr/lib/gcc/x86_64-linux-gnu',
    'lib/x86_64-linux-gnu', 'lib64',
    'usr/share/doc/libsdl3-0', 'usr/share/doc/libopus0', 'usr/share/doc/libvpx6',
    'usr/share/doc/libc6', 'usr/share/doc/gcc-10-base', 'usr/share/doc/libvulkan1',
]
GLIBC_LIBS = ('c', 'm', 'mvec', 'dl', 'pthread', 'rt', 'util')
GCC_FILES = 'crt*', 'libgcc.a', 'libgcc_eh.a', 'libgcc_s.so', 'libstdc++.a', 'libsupc++.a'
RELEASE_LIBS = (
    '-lvulkan', '-lSDL3', '-l:libopus.a', '-l:libvpx.a', '-l:libzstd.a',
    '-l:libstdc++.a', '-lm', '-lpthread', '-ldl',
)

ASTCENC_BUILDS = {
    'avx2': (
        ['-DASTCENC_SSE=41', '-DASTCENC_AVX=2', '-DASTCENC_POPCNT=1', '-DASTCENC_F16C=1', '-DASTCENC_X86_GATHERS=1'],
        ['-mavx2', '-mpopcnt', '-mf16c'],
    ),
    'sse2': (
        ['-DASTCENC_SSE=20', '-DASTCENC_AVX=0', '-DASTCENC_POPCNT=0', '-DASTCENC_F16C=0', '-DASTCENC_X86_GATHERS=0'],
        ['-msse2', '-mno-sse4.1'],
    ),
}

PYTHON_EXCLUDE = (
    'test', 'idlelib', 'turtledemo', '__pycache__', '*.a', '_dbm.*.so',
    'tkinter', '_tkinter*.so', 'tcl9.0', 'tk9.0', 'libtcl*', 'libtk*',
    'libX11*', 'libXau*', 'libxcb*', 'libXft*', 'libXrender*',
)

GLIBC_FLOOR = (2, 34)
APPRUN = (ROOT / 'installer' / 'core' / 'AppRun').read_text(encoding='utf-8')

DESKTOP_ENTRY = (
    '[Desktop Entry]\n'
    'Type=Application\n'
    'Name=TotK Recomp Setup\n'
    'Comment=Builds Tears of the Kingdom for this PC from your own game files\n'
    'Exec=AppRun\n'
    'Icon=totk-setup\n'
    'Categories=Game;\n'
    'Terminal=false\n'
)


def package(out, sysroot=None):
    path = os.pathsep.join([str(out / 'llvm/bin'), str(out / 'bin'), '/usr/bin', '/bin'])
    return Package(out, CHECK, python='python/bin/python3', ninja='bin/ninja', game='totk', libraries=('libSDL3.so.0',), sysroot=sysroot,
                   env=None if sysroot else {**os.environ, 'PATH': path}, probes=('--selftest', *PROBES), selftest=('--root', out),
                   python_env={**os.environ, 'PYTHONDONTWRITEBYTECODE': '1'})


def for_sysroot(sysroot):
    """clang's arguments to compile for the systems the release is for, whatever this one is."""
    return ['--target=x86_64-linux-gnu', f'--sysroot={sysroot}']


def strip_programs(folder, strip):
    for file in programs(folder, b'\x7fELF'):
        subprocess.run([str(strip), '--strip-unneeded', str(file)], check=True)


def build_llvm(out):
    top, llvm = f'LLVM-{LLVM_VERSION}-Linux-X64', out / 'llvm'
    unpacked = DOWNLOADS.unpack('llvm-linux', [f'{top}/{name}' for name in LLVM_MEMBERS], strip=1)
    shutil.copytree(unpacked, llvm, symlinks=True, ignore=shutil.ignore_patterns('.unpacked'))
    strip_programs(llvm / 'bin', llvm / 'bin/llvm-strip')
    run([llvm / 'bin/clang', '--version'])   # it has to start here at all
    return llvm


def full_sysroot():
    """The unpacked files of the Steam Runtime. Its links name files from the root of a system; here they become relative."""
    root = DOWNLOADS.unpack('sniper-sdk', SNIPER_MEMBERS, folder=WORK / 'sniper')
    for link in [path for path in root.rglob('*') if path.is_symlink()]:
        target = os.readlink(link)
        if target.startswith('/'):
            link.unlink()
            link.symlink_to(os.path.relpath(f'{root}{target}', link.parent))
    return root.resolve()


def build_deps(out, llvm, sysroot):
    """runtime/deps: the headers of Vulkan and its allocator, and zstd, compiled for the sysroot."""
    include, lib = out / 'runtime/deps/include', out / 'runtime/deps/lib'
    vulkan = DOWNLOADS.unpack('vulkan-headers-src', [f'Vulkan-Headers-1.4.363/{name}' for name in ('include', 'LICENSE.md')],
                              folder=WORK / 'vulkan-headers', strip=1)
    for name in 'vulkan', 'vk_video':
        shutil.copytree(vulkan / 'include' / name, include / name)
    zstd = DOWNLOADS.unpack('zstd-src', ['zstd-1.5.7'], folder=WORK / 'zstd', strip=1) / 'lib'
    if not (zstd / 'libzstd.a').is_file():
        compiler = ' '.join(map(str, [llvm / 'bin/clang', *for_sysroot(sysroot), '-fuse-ld=lld']))
        run(['make', '-C', zstd, f'-j{os.cpu_count() or 4}', 'libzstd.a', f'CC={compiler}', f'AR={llvm / "bin/llvm-ar"}',
             'ZSTD_LEGACY_SUPPORT=0', 'MOREFLAGS=-O2'], stdout=subprocess.DEVNULL)
    copy_files([(zstd / 'libzstd.a', 'libzstd.a')], lib)
    copy_files([(zstd / name, name) for name in ('zstd.h', 'zstd_errors.h')], include)
    copy_files([(DOWNLOADS.fetch('vma-header'), 'vk_mem_alloc.h')], include / 'vma')


def build_bin(out, llvm, sysroot):
    files = [(DOWNLOADS.unpack('ninja-linux') / 'ninja', 'ninja'),
             ((sysroot / 'usr/lib/x86_64-linux-gnu/libSDL3.so.0').resolve(), 'libSDL3.so.0')]
    for name in 'xlate', 'tkmerge':
        built = WORK / f'{name}-linux'
        run([sys.executable, ROOT / f'tools/build_{name}.py', '--out', built, '--llvm', llvm, '--sysroot', sysroot])
        files += [(built / f'totk_{name}{end}', f'totk_{name}{end}') for end in ('', '.id')]
    copy_files(files, out / 'bin')
    (out / 'bin/ninja').chmod(0o755)   # a zip file does not say that it is a program


def build_astcenc(out: Path, llvm: Path, sysroot: Path) -> None:
    src = DOWNLOADS.unpack(
        'astcenc-src',
        ['astc-encoder-5.7.1/Source/*.cpp', 'astc-encoder-5.7.1/Source/*.h',
         'astc-encoder-5.7.1/Source/*.in', 'astc-encoder-5.7.1/Source/ThirdParty',
         'astc-encoder-5.7.1/LICENSE.txt'],
        strip=1,
    ) / 'Source'
    work = WORK / 'astcenc-linux'
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)

    ver_in = (src / 'astcenccli_version.h.in').read_text(encoding='utf-8')
    (work / 'astcenccli_version.h').write_text(
        ver_in.replace('@astcencoder_VERSION@', '5.7.1').replace('@astcencoder_YEAR@', '2026'),
        encoding='utf-8',
    )

    dst = out / 'tools' / 'astcenc'
    dst.mkdir(parents=True, exist_ok=True)
    cc = [llvm / 'bin' / 'clang++', *for_sysroot(sysroot)]
    flags = [
        '-std=c++14', '-O3', '-DNDEBUG', '-flto', '-pthread', '-ffp-contract=off',
        '-fno-unsafe-math-optimizations', '-fno-math-errno', '-fno-strict-aliasing', '-w',
        '-DASTCENC_NEON=0', '-DASTCENC_SVE=0', '-I', src, '-I', work,
    ]
    for isa, (defs, isa_flags) in ASTCENC_BUILDS.items():
        obj_dir = work / isa
        obj_dir.mkdir()
        jobs = []
        for cpp in sorted(src.glob('*.cpp')):
            opts = ['-msse2', '-mno-sse4.1'] if cpp.name.startswith('astcenccli_entry') else isa_flags
            jobs.append([*cc, *flags, *defs, *opts, '-c', cpp, '-o', obj_dir / f'{cpp.stem}.o'])
        with ThreadPoolExecutor(os.cpu_count() or 4) as pool:
            list(pool.map(lambda c: subprocess.run([str(x) for x in c], check=True), jobs))
        run([
            *cc, '-fuse-ld=lld', '-flto', '-O3', '-pthread', '-static-libstdc++', '-static-libgcc', '-s',
            *sorted(obj_dir.glob('*.o')), '-o', dst / f'astcenc-{isa}',
        ])


def missing_platform_symbols(nm_output: str) -> list[str]:
    used, defined = set(), set()
    for kind, sym in re.findall(r'\b([A-Za-z]) (plat_\w+)\s*$', nm_output, re.M):
        (used if kind == 'U' else defined).add(sym)
    return sorted(used - defined)


def check_platform_symbols(lib: Path) -> None:
    res = subprocess.run(['nm', str(lib)], capture_output=True, text=True, check=True)
    if ' T plat_' not in res.stdout:
        sys.exit(f'{lib.name}: nm returned no defined plat_* symbols')
    missing = missing_platform_symbols(res.stdout)
    if missing:
        sys.exit(f'{lib.name}: undefined Linux platform symbols: {", ".join(missing)}')


def write_icon(runtime):
    """The largest picture of the Windows icon, for the window and the desktop."""
    from PIL import Image
    with Image.open(ROOT / 'runtime/totk.ico') as icon:
        icon.size = max(icon.ico.sizes())
        icon.convert('RGBA').save(runtime / 'totk.png')


def dependencies(file):
    """The files a compiler's dependency file (-MD) names."""
    return set(file.read_text(encoding='utf-8', errors='replace').replace('\\\n', ' ').split())


def used_files(out, llvm, sysroot, compiled):
    """What builds with this release read in the sysroot: the headers of the runtime's library (compiled is the folder of
    its build) and of the sources an installation compiles, and what a link of the game opens."""
    folder, clang = CHECK / 'sysroot-probe', [llvm / 'bin/clang', *for_sysroot(sysroot)]
    shutil.rmtree(folder, ignore_errors=True)
    folder.mkdir(parents=True)
    names = set().union(*map(dependencies, compiled.rglob('*.d')))
    for name in sorted(build_game.INSTALL_SIDE):
        listed = folder / f'{name}.d'
        listed.parent.mkdir(parents=True, exist_ok=True)
        subprocess.run([*map(str, clang), '-I', str(out / 'runtime'), '-I', str(out / 'runtime/deps/include'), '-I', str(compiled), '-fsyntax-only',
                        '-MD', '-MF', str(listed), str(out / 'runtime' / name)], capture_output=True)
        if listed.is_file():   # a source that needs a generated header stops there; the library's build had the same ones
            names |= dependencies(listed)
    link = [*clang, *build_kit.LINUX_LINK[:3], '-Wl,--trace', '-Wl,--unresolved-symbols=ignore-all', '-Wl,--whole-archive',
            out / 'runtime/libtotkrt.a', '-Wl,--no-whole-archive', '-L', out / 'runtime/deps/lib', *RELEASE_LIBS, '-o', folder / 'game']
    linked = subprocess.run(list(map(str, link)), capture_output=True, text=True)
    if linked.returncode:
        sys.exit(f'sysroot link trace failed:\n{linked.stderr[-3000:]}')
    names |= {line.split('(')[0] for line in linked.stdout.splitlines()}   # a member of a library is in brackets behind it
    absolute = {Path(name) for name in names if name.startswith('/')}
    inside = sysroot.resolve()
    return {path for path in absolute | {path.resolve() for path in absolute} if path.is_relative_to(inside) and path.exists()}


def system_files(sysroot):
    """And what they may need besides, as other compilers' options, mods or a newer runtime ask for more: all headers of
    the C library and the kernel's, the libraries of glibc and gcc, and the start-up code."""
    include, lib, usr_lib = sysroot / 'usr/include', sysroot / 'lib/x86_64-linux-gnu', sysroot / 'usr/lib/x86_64-linux-gnu'
    own = include / 'x86_64-linux-gnu'
    gcc = next((sysroot / 'usr/lib/gcc/x86_64-linux-gnu').iterdir())
    found = {path for folder in (own / 'bits', own / 'sys', own / 'gnu', own / 'asm', include / 'linux', include / 'asm-generic')
             for path in folder.rglob('*')}
    for folder, patterns in ((include, ['*.h']), (own, ['*.h']), (usr_lib, ['*crt*.o']), (sysroot / 'lib64', ['ld-linux*']), (gcc, GCC_FILES),
                             (lib, ['ld-linux*', 'libgcc_s.so*', *(f'lib{name}.so*' for name in GLIBC_LIBS)])):
        found.update(path for pattern in patterns for path in folder.glob(pattern))
    found.update(path for name in GLIBC_LIBS for path in usr_lib.glob(f'lib{name}[._]*') if path.suffix == '.a' or '.so' in path.name)
    return {path for path in found if path.is_symlink() or path.is_file()}


def build_sysroot(out, sysroot, files):
    """llvm/sysroot: the given files, every link on the way to them, and what the links lead to."""
    target, todo, done = out / 'llvm/sysroot', list(files), set()
    while todo:
        path = Path(os.path.normpath(todo.pop()))
        if path in done or not path.is_relative_to(sysroot):
            continue
        done.add(path)
        copy = target / path.relative_to(sysroot)
        copy.parent.mkdir(parents=True, exist_ok=True)
        if path.is_symlink():
            copy.symlink_to(os.readlink(path))
            todo += [path.parent / os.readlink(path), path.resolve()]
        elif path.is_file():
            shutil.copy2(path, copy)
    print(f'sysroot: {sum(path.is_file() for path in target.rglob("*"))} files, {mib(dir_size(target))}')


def build_python(out: Path) -> None:
    """Bundle standalone CPython 3.14 without Tcl/Tk, X11 libs, _dbm, or cryptography."""
    src = DOWNLOADS.unpack('python-linux') / 'python'
    py_dir = out / 'python'
    shutil.copytree(src, py_dir, symlinks=True, ignore=shutil.ignore_patterns(*PYTHON_EXCLUDE))
    exe = py_dir / 'bin' / 'python3'
    env = dict(os.environ, PIP_DISABLE_PIP_VERSION_CHECK='1')
    run([exe, '-m', 'pip', 'install', '--no-compile', '--only-binary', ':all:',
         '-r', ROOT / 'tools' / 'requirements-installer.txt'], env=env, stdout=subprocess.DEVNULL)
    run([exe, '-m', 'pip', 'uninstall', '-y', 'pip'], stdout=subprocess.DEVNULL)
    strip_programs(py_dir, out / 'llvm' / 'bin' / 'llvm-strip')

    site = next(py_dir.glob('lib/python3.*/site-packages'))
    (site / 'totk-release.pth').write_text('../../../..\n../../../../tools\n../../../../recomp\n', encoding='utf-8')
    res = subprocess.run(
        [str(exe), '-c', 'import numpy, lz4.block, fontTools.ttLib, PIL; print("python ok: numpy", numpy.__version__)'],
        cwd='/', capture_output=True, text=True,
    )
    if res.returncode:
        sys.exit('bundled python check failed:\n' + res.stderr)
    print(res.stdout.strip())


def collect_licenses(out, sysroot):
    target, astcenc = out / 'licenses', WORK / 'astcenc-src'
    license_texts.copy_texts(target, 'linux')
    # The packages of the Steam Runtime come with Debian's copyright files
    debian = {'libsdl3-0': 'SDL3', 'libopus0': 'opus', 'libvpx6': 'libvpx', 'libc6': 'glibc', 'gcc-10-base': 'libstdc++', 'libvulkan1': 'vulkan-loader'}
    ours = {
        'llvm': DOWNLOADS.fetch('llvm-license'),
        'vulkan-headers': WORK / 'vulkan-headers/LICENSE.md',
        'zstd': WORK / 'zstd/LICENSE',
        'python': next((out / 'python/lib').glob('python3.*')) / 'LICENSE.txt',
        'FidelityFX-FSR': ROOT / 'runtime/shaders/ffx/LICENSE.txt',
        'FidelityFX-SDK': ROOT / 'runtime/third_party/FidelityFX/LICENSE.txt',
        'MacNativeGames': MAIN_ROOT / 'refs/MacNativeGames/LICENSE',
        'astcenc': astcenc / 'LICENSE.txt',
    }
    copy_files([*((sysroot / 'usr/share/doc' / package / 'copyright', f'{name}-copyright.txt') for package, name in debian.items()),
                *((file, f'{name}-LICENSE.txt') for name, file in ours.items())], target)
    with tarfile.open(DOWNLOADS.fetch('libvpx-src')) as source:
        (target / 'libvpx-PATENTS.txt').write_bytes(source.extractfile('libvpx-1.17.0/PATENTS').read())
    # These two have their licence at the top of the source
    tinyexr = (astcenc / 'Source/ThirdParty/tinyexr.h').read_text(encoding='utf-8')
    (target / 'astcenc-tinyexr-LICENSE.txt').write_text(tinyexr.split('// End of OpenEXR license')[0].split('\n', 2)[2], encoding='utf-8')
    allocator = (out / 'runtime/deps/include/vma/vk_mem_alloc.h').read_text(encoding='utf-8')
    (target / 'vulkan-memory-allocator-LICENSE.txt').write_text(allocator.split('*/')[0].lstrip('/*') + '\n', encoding='utf-8')


def build_entry(out):
    """What an AppImage starts and shows."""
    (out / 'AppRun').write_text(APPRUN, encoding='utf-8', newline='\n')
    (out / 'AppRun').chmod(0o755)
    (out / 'totk-setup.desktop').write_text(DESKTOP_ENTRY, encoding='utf-8', newline='\n')
    copy_files([(ROOT / 'recomplauncher.json', 'recomplauncher.json'), (out / 'runtime/totk.png', 'totk-setup.png')], out)
    (out / '.DirIcon').symlink_to('totk-setup.png')


def write_appimage(out, path):
    """APPIMAGE_EXTRACT_AND_RUN: the packer is an AppImage too, and starts without FUSE that way."""
    packer = DOWNLOADS.fetch('appimagetool')
    packer.chmod(0o755)
    path.parent.mkdir(parents=True, exist_ok=True)
    run([packer, '--no-appstream', '--runtime-file', DOWNLOADS.fetch('appimage-runtime'), out, path],
        env={**os.environ, 'ARCH': 'x86_64', 'APPIMAGE_EXTRACT_AND_RUN': '1'})
    print(f'{path}: {mib(path.stat().st_size)}')


def check_glibc(out):
    """No program of the release may need a newer glibc than GLIBC_FLOOR. The sysroot's own files are not run."""
    needs = {}
    for file in programs(out, b'\x7fELF'):
        if not file.is_relative_to(out / 'llvm/sysroot'):
            said = subprocess.run(['readelf', '-V', str(file)], capture_output=True, text=True, check=True).stdout
            needs[file.relative_to(out).as_posix()] = glibc_needed(said)
    def text(version):
        return '.'.join(map(str, version))
    newer = [f'{name} ({text(version)})' for name, version in needs.items() if version > GLIBC_FLOOR]
    if newer:
        sys.exit(f'glibc check failed: newer than {text(GLIBC_FLOOR)} is needed by {", ".join(newer[:8])}')
    print(f'glibc check: max {text(max(needs.values(), default=(0, 0)))} (floor {text(GLIBC_FLOOR)})')


def check_programs(out: Path) -> None:
    win_bins = []
    for item in sorted(out.rglob('*')):
        if item.is_file():
            with open(item, 'rb') as f:
                if f.read(2) == b'MZ':
                    win_bins.append(str(item.relative_to(out)))
    if win_bins:
        sys.exit(f'Windows binaries in Linux release: {", ".join(win_bins)}')

    env = {k: v for k, v in os.environ.items() if k != 'ASTCENC'}
    env['PYTHONDONTWRITEBYTECODE'] = '1'
    run([
        out / 'python' / 'bin' / 'python3', '-c',
        'import sys, numpy as np, txtg; from pathlib import Path; exe = Path(txtg.find_astcenc()); '
        'assert exe.parent == Path(sys.argv[1]) / "tools" / "astcenc", exe; '
        'img = np.full((8, 8, 4), (200, 120, 40, 255), np.uint8); blk = txtg.Block(4, 4, 16); '
        'back = txtg.astc_decode(txtg.astc_encode(img, blk), 8, 8, blk); '
        'assert np.abs(back.astype(int) - img).max() <= 2, back; print("astcenc ok:", exe.name)',
        out,
    ], cwd='/', env=env)


def check_no_legacy(out):
    parts = 'hactool', '_tkinter.', 'libtcl', 'libtk', 'libXft', 'sv_ttk'
    bad = [path.relative_to(out).as_posix() for path in out.rglob('*') if any(part in path.name for part in parts)]
    if bad:
        sys.exit('legacy components found in Linux release: ' + ', '.join(bad[:10]))


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--out', type=Path, required=True, help='output Linux release folder (replaced)')
    parser.add_argument('--appimage', type=Path, help='pack output folder as this AppImage')
    parser.add_argument('--no-pgo', action='store_true', help='omit PGO profiles')
    parser.add_argument('--prove', action='store_true', help='compile and probe an existing release folder')
    parser.add_argument('--cpu', choices=('v2', 'v3'), default='v3', help='CPU target for --prove')
    a = parser.parse_args(argv)
    out = a.out.resolve()
    if a.prove:
        package(out).prove(CHECK / 'game', a.cpu)
        return 0

    sysroot = full_sysroot()
    release = package(out, sysroot)
    release.start_anew()
    llvm = build_llvm(out)
    build_deps(out, llvm, sysroot)
    build_bin(out, llvm, sysroot)
    trained = {} if a.no_pgo else windows.profiles()
    compiled = release.build_runtime(llvm, trained)
    for library in sorted((out / 'runtime').glob('libtotkrt*.a')):
        check_platform_symbols(library)
    write_icon(out / 'runtime')
    build_sysroot(out, sysroot, used_files(out, llvm, sysroot, compiled) | system_files(sysroot))
    build_python(out)
    windows.build_sources(out, trained)
    build_astcenc(out, llvm, sysroot)
    (out / 'VERSION').write_text(make_custom_setup.custom_version() + '\n', encoding='utf-8')
    collect_licenses(out, sysroot)
    license_texts.require_texts(out, 'linux')
    build_entry(out)
    release.check_content()
    check_glibc(out)
    check_programs(out)
    check_no_legacy(out)
    release.check_setup()
    release.print_sizes()
    if a.appimage:
        write_appimage(out, a.appimage.resolve())
    return 0


if __name__ == '__main__':
    sys.exit(main())
