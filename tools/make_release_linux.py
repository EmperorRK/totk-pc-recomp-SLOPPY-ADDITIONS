"""Assemble the Linux release folder and optional AppImage for TotK Recomp Setup.

    python tools/make_release_linux.py --out build/release/TotK-Setup-linux [--appimage ...]
    python tools/make_release_linux.py --out build/release/TotK-Setup-linux --prove [--cpu v3|v2]

Targets the Steam Runtime 3 "sniper" SDK sysroot (glibc 2.31) and ships the web-based Setup
(installer/core/) without Tcl/Tk, Xft/Xrender, hactool, cryptography/cffi/pycparser, or
vendored extraction scripts.
"""
from __future__ import annotations

import argparse
import os
import re
import shutil
import subprocess
import sys
import tarfile
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import build_game  # noqa: E402
import build_kit  # noqa: E402
import license_texts  # noqa: E402
import make_custom_setup  # noqa: E402
import make_release as mr  # noqa: E402
import runtime_abi  # noqa: E402

ROOT = mr.ROOT
MAIN_ROOT = mr.MAIN_ROOT
WORK = mr.WORK
CHECK = MAIN_ROOT / 'build' / 'release-linux-check'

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
mr.PINS.update(PINS)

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
GCC_LIBS = {'libgcc.a', 'libgcc_eh.a', 'libgcc_s.so', 'libstdc++.a', 'libsupc++.a'}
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


def run(cmd, **kw):
    return mr.run(cmd, **kw)


def tar_extract(name: str, dest: Path, members: list[str], strip: int = 0) -> Path:
    stamp = dest / '.unpacked'
    key = '\n'.join((mr.PINS[name][1], str(strip), *members))
    if stamp.is_file() and stamp.read_text(encoding='utf-8') == key:
        return dest
    shutil.rmtree(dest, ignore_errors=True)
    dest.mkdir(parents=True)
    archive = mr.fetch(name)
    t0 = time.time()
    run(['tar', '-xf', archive, '-C', dest, f'--strip-components={strip}',
         '--wildcards', '--no-wildcards-match-slash', *members])
    print(f'{name}: unpacked in {time.time() - t0:.0f} s')
    stamp.write_text(key, encoding='utf-8')
    return dest


def strip_elfs(folder: Path, strip_bin: Path) -> None:
    for item in sorted(folder.rglob('*')):
        if item.is_file() and not item.is_symlink():
            with open(item, 'rb') as f:
                if f.read(4) == b'\x7fELF':
                    subprocess.run([str(strip_bin), '--strip-unneeded', str(item)], check=True)


def build_llvm(out: Path) -> Path:
    top = f'LLVM-{LLVM_VERSION}-Linux-X64'
    src = tar_extract('llvm-linux', WORK / 'llvm-linux', [f'{top}/{m}' for m in LLVM_MEMBERS], strip=1)
    dst = out / 'llvm'
    shutil.copytree(src, dst, symlinks=True, ignore=shutil.ignore_patterns('.unpacked'))
    strip_elfs(dst / 'bin', dst / 'bin' / 'llvm-strip')
    res = subprocess.run([str(dst / 'bin' / 'clang'), '--version'], capture_output=True, text=True)
    if res.returncode:
        sys.exit(f'bundled clang failed to start:\n{res.stderr}')
    print(res.stdout.splitlines()[0])
    return dst


def full_sysroot() -> Path:
    root = WORK / 'sniper'
    if (root / '.relinked').is_file():
        return root
    tar_extract('sniper-sdk', root, SNIPER_MEMBERS)
    for item in root.rglob('*'):
        if item.is_symlink() and os.readlink(item).startswith('/'):
            target = root / os.readlink(item).lstrip('/')
            item.unlink()
            item.symlink_to(os.path.relpath(target, item.parent))
    (root / '.relinked').write_text('', encoding='utf-8')
    return root


def sysroot_cc(llvm: Path, sysroot: Path) -> str:
    return f'{llvm / "bin" / "clang"} --target=x86_64-linux-gnu --sysroot={sysroot} -fuse-ld=lld'


def build_deps(out: Path, llvm: Path, sysroot: Path) -> None:
    deps = out / 'runtime' / 'deps'
    (deps / 'include' / 'vma').mkdir(parents=True, exist_ok=True)
    (deps / 'lib').mkdir(parents=True, exist_ok=True)

    vk = tar_extract(
        'vulkan-headers-src', WORK / 'vulkan-headers',
        ['Vulkan-Headers-1.4.363/include', 'Vulkan-Headers-1.4.363/LICENSE.md'], strip=1,
    )
    for sub in ('vulkan', 'vk_video'):
        shutil.copytree(vk / 'include' / sub, deps / 'include' / sub)
    shutil.copy2(mr.fetch('vma-header'), deps / 'include' / 'vma' / 'vk_mem_alloc.h')

    zs = tar_extract('zstd-src', WORK / 'zstd', ['zstd-1.5.7'], strip=1)
    lib_dir = zs / 'lib'
    if not (lib_dir / 'libzstd.a').is_file():
        run([
            'make', '-C', lib_dir, f'-j{os.cpu_count() or 4}', 'libzstd.a',
            f'CC={sysroot_cc(llvm, sysroot)}', f'AR={llvm / "bin" / "llvm-ar"}',
            'ZSTD_LEGACY_SUPPORT=0', 'MOREFLAGS=-O2',
        ], stdout=subprocess.DEVNULL)
    shutil.copy2(lib_dir / 'libzstd.a', deps / 'lib' / 'libzstd.a')
    for hdr in ('zstd.h', 'zstd_errors.h'):
        shutil.copy2(lib_dir / hdr, deps / 'include' / hdr)


def build_bin(out: Path, llvm: Path, sysroot: Path) -> None:
    bin_dir = out / 'bin'
    bin_dir.mkdir(parents=True, exist_ok=True)

    ninja_src = mr.unpack('ninja-linux') / 'ninja'
    shutil.copy2(ninja_src, bin_dir / 'ninja')
    (bin_dir / 'ninja').chmod(0o755)

    xl_out = WORK / 'xlate-linux'
    run([sys.executable, ROOT / 'tools' / 'build_xlate.py',
         '--out', xl_out, '--llvm', llvm, '--sysroot', sysroot])
    for name in ('totk_xlate', 'totk_xlate.id'):
        shutil.copy2(xl_out / name, bin_dir / name)

    tm_out = WORK / 'tkmerge-linux'
    run([sys.executable, ROOT / 'tools' / 'build_tkmerge.py',
         '--out', tm_out, '--llvm', llvm, '--sysroot', sysroot])
    for name in ('totk_tkmerge', 'totk_tkmerge.id'):
        shutil.copy2(tm_out / name, bin_dir / name)

    sdl = (sysroot / 'usr' / 'lib' / 'x86_64-linux-gnu' / 'libSDL3.so.0').resolve()
    shutil.copy2(sdl, bin_dir / 'libSDL3.so.0')


def build_astcenc(out: Path, llvm: Path, sysroot: Path) -> None:
    src = tar_extract(
        'astcenc-src', WORK / 'astcenc-src',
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
    cc = [llvm / 'bin' / 'clang++', '--target=x86_64-linux-gnu', f'--sysroot={sysroot}']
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


def runtime_lib(out: Path, llvm: Path, sysroot: Path, pgo_map: dict[str, Path]) -> Path:
    tag = mr.lifted_version()
    rt = out / 'runtime'
    newest = sorted(pgo_map.items())[-1:]
    last_build = CHECK / 'rtlib-v2'
    for cpu, lib_name in (('v3', 'libtotkrt.a'), ('v2', 'libtotkrt-v2.a')):
        last_build = CHECK / f'rtlib-{cpu}'
        shutil.rmtree(last_build, ignore_errors=True)
        run([
            sys.executable, ROOT / 'tools' / 'build_game.py',
            '--make-runtime-lib', '--toolchain', llvm, '--sysroot', sysroot, '--cpu', cpu,
            '--deps', out / 'runtime' / 'deps', '--ninja', out / 'bin' / 'ninja',
            '--version', tag, '--gen', MAIN_ROOT / 'generated' / tag, '--out', last_build,
            *(['--pgo', newest[0][1]] if newest else []),
        ])
        shutil.copy2(last_build / 'libtotkrt.a', rt / lib_name)

    shutil.copy2(ROOT / 'runtime' / 'tex_astc.c', rt / 'tex_astc.c')
    for path in sorted((ROOT / 'runtime').rglob('*')):
        if path.is_file() and path.suffix in mr.RUNTIME_SUFFIXES:
            rel = path.relative_to(ROOT / 'runtime')
            if rel.parts[0] == 'deps':
                continue
            (rt / rel).parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(path, rt / rel)
    for name in build_game.INSTALL_SIDE:
        shutil.copy2(ROOT / 'runtime' / name, rt / name)
    runtime_abi.write_abi_files(ROOT / 'runtime', rt)

    from PIL import Image
    with Image.open(ROOT / 'runtime' / 'totk.ico') as ico:
        ico.size = max(ico.ico.sizes())
        ico.convert('RGBA').save(rt / 'totk.png')

    for lib_name in ('libtotkrt.a', 'libtotkrt-v2.a'):
        check_platform_symbols(rt / lib_name)
    return last_build


def used_sysroot_files(out: Path, llvm: Path, sysroot: Path, rtlib_build: Path) -> set[Path]:
    tokens: set[str] = set()
    for dep in rtlib_build.rglob('*.d'):
        tokens.update(re.findall(r'\S+', dep.read_text(encoding='utf-8', errors='replace').replace('\\\n', ' ')))

    probe = CHECK / 'sysroot-probe'
    shutil.rmtree(probe, ignore_errors=True)
    probe.mkdir(parents=True)
    cc = [
        llvm / 'bin' / 'clang', '--target=x86_64-linux-gnu', f'--sysroot={sysroot}',
        '-I', out / 'runtime', '-I', out / 'runtime' / 'deps' / 'include', '-I', CHECK / 'rtlib',
    ]
    for idx, src in enumerate(out / 'runtime' / n for n in sorted(build_game.INSTALL_SIDE)):
        dep_out = probe / f'{idx}.d'
        subprocess.run([str(x) for x in [*cc, '-fsyntax-only', '-MD', '-MF', dep_out, src]], capture_output=True)
        if dep_out.is_file():
            tokens.update(re.findall(r'\S+', dep_out.read_text(encoding='utf-8', errors='replace').replace('\\\n', ' ')))

    trace = subprocess.run([
        str(x) for x in [
            llvm / 'bin' / 'clang', '--target=x86_64-linux-gnu', f'--sysroot={sysroot}',
            *build_kit.LINUX_LINK[:3], '-Wl,--trace', '-Wl,--unresolved-symbols=ignore-all',
            '-Wl,--whole-archive', out / 'runtime' / 'libtotkrt.a', '-Wl,--no-whole-archive',
            '-L', out / 'runtime' / 'deps' / 'lib', *RELEASE_LIBS, '-o', probe / 'trace.out',
        ]
    ], capture_output=True, text=True)
    if trace.returncode:
        sys.exit(f'sysroot link trace failed:\n{trace.stderr[-3000:]}')
    tokens.update(line.split('(')[0] for line in trace.stdout.splitlines())

    root_prefix = str(sysroot.resolve()) + '/'
    picked: set[Path] = set()
    for tok in tokens:
        p = Path(tok)
        if not p.is_absolute():
            continue
        for cand in (p, p.resolve()):
            if str(cand).startswith(root_prefix) and cand.exists():
                picked.add(cand)

    inc = sysroot / 'usr' / 'include'
    arch = inc / 'x86_64-linux-gnu'
    picked.update(p for p in [*inc.glob('*.h'), *arch.glob('*.h')] if p.is_file())
    for sub in (arch / 'bits', arch / 'sys', arch / 'gnu', arch / 'asm', inc / 'linux', inc / 'asm-generic'):
        picked.update(p for p in sub.rglob('*') if p.is_file() or p.is_symlink())

    usr_lib = sysroot / 'usr' / 'lib' / 'x86_64-linux-gnu'
    sys_lib = sysroot / 'lib' / 'x86_64-linux-gnu'
    for name in GLIBC_LIBS:
        picked.update(p for p in usr_lib.glob(f'lib{name}[._]*') if p.suffix in ('.so', '.a') or '.so' in p.name)
        picked.update(sys_lib.glob(f'lib{name}.so*'))
    picked.update(usr_lib.glob('*crt*.o'))
    picked.update((sysroot / 'lib64').glob('ld-linux*'))
    picked.update(sys_lib.glob('ld-linux*'))
    picked.update(sys_lib.glob('libgcc_s.so*'))
    gcc_dir = next((sysroot / 'usr' / 'lib' / 'gcc' / 'x86_64-linux-gnu').iterdir())
    picked.update(p for p in gcc_dir.iterdir() if p.name.startswith('crt') or p.name in GCC_LIBS)
    return picked


def _symlink_chain(path: Path) -> list[Path]:
    chain = [path]
    while chain[-1].is_symlink() and len(chain) < 16:
        chain.append(chain[-1].parent / os.readlink(chain[-1]))
    return chain


def build_sysroot(out: Path, sysroot: Path, files: set[Path]) -> None:
    dst = out / 'llvm' / 'sysroot'
    expanded = {Path(os.path.normpath(hop)) for f in files for hop in _symlink_chain(f)}
    for item in sorted(expanded):
        rel = item.relative_to(sysroot)
        target = dst / rel
        target.parent.mkdir(parents=True, exist_ok=True)
        if item.is_symlink():
            if not target.is_symlink():
                target.symlink_to(os.readlink(item))
        elif not target.exists():
            shutil.copy2(item, target)
    for link in [p for p in dst.rglob('*') if p.is_symlink()]:
        resolved = (sysroot / link.relative_to(dst)).resolve()
        mirrored = dst / resolved.relative_to(sysroot.resolve())
        if not mirrored.exists():
            mirrored.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(resolved, mirrored)
    print(f'sysroot: {sum(1 for p in dst.rglob("*") if p.is_file())} files, {mr.mib(mr.dir_size(dst))}')


def build_python(out: Path) -> None:
    """Bundle standalone CPython 3.14 without Tcl/Tk, X11 libs, _dbm, or cryptography."""
    src = mr.unpack('python-linux') / 'python'
    py_dir = out / 'python'
    shutil.copytree(src, py_dir, symlinks=True, ignore=shutil.ignore_patterns(*PYTHON_EXCLUDE))
    exe = py_dir / 'bin' / 'python3'
    env = dict(os.environ, PIP_DISABLE_PIP_VERSION_CHECK='1')
    run([exe, '-m', 'pip', 'install', '--no-compile', '--only-binary', ':all:',
         '-r', ROOT / 'tools' / 'requirements-installer.txt'], env=env, stdout=subprocess.DEVNULL)
    run([exe, '-m', 'pip', 'uninstall', '-y', 'pip'], stdout=subprocess.DEVNULL)
    strip_elfs(py_dir, out / 'llvm' / 'bin' / 'llvm-strip')

    site = next(py_dir.glob('lib/python3.*/site-packages'))
    (site / 'totk-release.pth').write_text('../../../..\n../../../../tools\n../../../../recomp\n', encoding='utf-8')
    res = subprocess.run(
        [str(exe), '-c', 'import numpy, lz4.block, fontTools.ttLib, PIL; print("python ok: numpy", numpy.__version__)'],
        cwd='/', capture_output=True, text=True,
    )
    if res.returncode:
        sys.exit('bundled python check failed:\n' + res.stderr)
    print(res.stdout.strip())


def _py_version(out: Path) -> str:
    return next((out / 'python' / 'lib').glob('python3.*')).name.removeprefix('python')


def collect_licenses(out: Path, sysroot: Path) -> None:
    lic = out / 'licenses'
    lic.mkdir(parents=True, exist_ok=True)
    doc = sysroot / 'usr' / 'share' / 'doc'
    license_texts.copy_texts(lic, 'linux')
    pairs = (
        (mr.fetch('llvm-license'), 'llvm-LICENSE.txt'),
        (doc / 'libsdl3-0' / 'copyright', 'SDL3-copyright.txt'),
        (doc / 'libopus0' / 'copyright', 'opus-copyright.txt'),
        (doc / 'libvpx6' / 'copyright', 'libvpx-copyright.txt'),
        (doc / 'libc6' / 'copyright', 'glibc-copyright.txt'),
        (doc / 'gcc-10-base' / 'copyright', 'libstdc++-copyright.txt'),
        (doc / 'libvulkan1' / 'copyright', 'vulkan-loader-copyright.txt'),
        (WORK / 'vulkan-headers' / 'LICENSE.md', 'vulkan-headers-LICENSE.txt'),
        (WORK / 'zstd' / 'LICENSE', 'zstd-LICENSE.txt'),
        (out / 'python' / 'lib' / f'python{_py_version(out)}' / 'LICENSE.txt', 'python-LICENSE.txt'),
        (ROOT / 'runtime' / 'shaders' / 'ffx' / 'LICENSE.txt', 'FidelityFX-FSR-LICENSE.txt'),
        (ROOT / 'runtime' / 'third_party' / 'FidelityFX' / 'LICENSE.txt', 'FidelityFX-SDK-LICENSE.txt'),
        (MAIN_ROOT / 'refs' / 'MacNativeGames' / 'LICENSE', 'MacNativeGames-LICENSE.txt'),
        (WORK / 'astcenc-src' / 'LICENSE.txt', 'astcenc-LICENSE.txt'),
    )
    for src, dst_name in pairs:
        shutil.copy2(src, lic / dst_name)
    with tarfile.open(mr.fetch('libvpx-src')) as tf:
        (lic / 'libvpx-PATENTS.txt').write_bytes(tf.extractfile('libvpx-1.17.0/PATENTS').read())
    tinyexr = (WORK / 'astcenc-src' / 'Source' / 'ThirdParty' / 'tinyexr.h').read_text(encoding='utf-8')
    (lic / 'astcenc-tinyexr-LICENSE.txt').write_text(
        tinyexr.split('// End of OpenEXR license')[0].split('\n', 2)[2], encoding='utf-8'
    )
    vma_head = (out / 'runtime' / 'deps' / 'include' / 'vma' / 'vk_mem_alloc.h').read_text(encoding='utf-8').split('*/')[0]
    (lic / 'vulkan-memory-allocator-LICENSE.txt').write_text(vma_head.lstrip('/*') + '\n', encoding='utf-8')


def build_entry(out: Path) -> None:
    apprun = out / 'AppRun'
    apprun.write_text(APPRUN, encoding='utf-8', newline='\n')
    apprun.chmod(0o755)
    shutil.copy2(ROOT / 'recomplauncher.json', out / 'recomplauncher.json')
    (out / 'totk-setup.desktop').write_text(DESKTOP_ENTRY, encoding='utf-8', newline='\n')
    shutil.copy2(out / 'runtime' / 'totk.png', out / 'totk-setup.png')
    (out / '.DirIcon').symlink_to('totk-setup.png')


def write_appimage(out: Path, path: Path) -> None:
    tool = mr.fetch('appimagetool')
    tool.chmod(0o755)
    runtime = mr.fetch('appimage-runtime')
    path.parent.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, ARCH='x86_64', APPIMAGE_EXTRACT_AND_RUN='1')
    run([tool, '--no-appstream', '--runtime-file', runtime, out, path], env=env)
    print(f'{path}: {mr.mib(path.stat().st_size)}')


def check_glibc(out: Path) -> None:
    newest, holders = (0, 0), []
    for item in sorted(out.rglob('*')):
        if not item.is_file() or item.is_symlink() or (out / 'llvm' / 'sysroot') in item.parents:
            continue
        with open(item, 'rb') as f:
            if f.read(4) != b'\x7fELF':
                continue
        txt = subprocess.run(['readelf', '-V', str(item)], capture_output=True, text=True).stdout
        req = max((tuple(map(int, v.split('.'))) for v in re.findall(r'GLIBC_(\d+\.\d+(?:\.\d+)?)', txt)),
                  default=(0, 0))
        if req > newest:
            newest, holders = req, []
        if req == newest:
            holders.append(str(item.relative_to(out)))
    floor_str = '.'.join(map(str, GLIBC_FLOOR))
    if newest > GLIBC_FLOOR:
        sys.exit(f'glibc check failed: {", ".join(holders[:8])} need {".".join(map(str, newest))} > {floor_str}')
    print(f'glibc check: max {".".join(map(str, newest))} (floor {floor_str})')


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


def check_bundle(out: Path) -> None:
    bad = [p.relative_to(out).as_posix() for p in out.rglob('*')
           if any(tok in p.name for tok in ('hactool', '_tkinter.', 'libtcl', 'libtk', 'libXft', 'sv_ttk'))]
    if bad:
        sys.exit('legacy components found in Linux release: ' + ', '.join(bad[:10]))

    py = out / 'python' / 'bin' / 'python3'
    env = dict(os.environ, PYTHONDONTWRITEBYTECODE='1')
    res = subprocess.run(
        [str(py), '-c',
         'import sys; from pathlib import Path; import installer.layout as L; '
         'lay = L.release_layout(Path(sys.argv[1])); '
         'm3, m2 = lay.missing("v3"), lay.missing("v2"); '
         'print("layout:", lay.release, "missing_v3:", m3, "missing_v2:", m2); '
         'sys.exit(1 if (m3 or m2) else 0)', str(out)],
        cwd='/', env=env, capture_output=True, text=True, timeout=60,
    )
    if res.returncode:
        sys.exit(f'layout check failed:\n{res.stdout}\n{res.stderr}')
    print(res.stdout.strip())

    chk = CHECK / 'bundle'
    shutil.rmtree(chk, ignore_errors=True)
    res = subprocess.run(
        [str(py), '-m', 'installer.core.command', '--lang', 'en-US', '--dest', str(chk / 'install')],
        cwd='/', env=env, capture_output=True, text=True, timeout=120,
    )
    if res.returncode != 1 or not res.stdout.strip():
        sys.exit(f'command check failed: rc={res.returncode}\n{res.stdout[-1000:]}\n{res.stderr[-1000:]}')
    print('bundle check: installer.core.command ran and rejected missing inputs cleanly')

    res = subprocess.run(
        [str(py), '-m', 'installer.gui', '--selftest', '--root', str(out)],
        cwd='/', env=env, capture_output=True, text=True, timeout=120,
    )
    if res.returncode:
        sys.exit(f'window selftest failed (rc={res.returncode}):\n{res.stdout[-1000:]}\n{res.stderr[-1000:]}')
    print(res.stdout.strip())


def prove(out: Path, cpu: str = 'v3') -> None:
    out = out.resolve()
    tag = mr.lifted_version()
    gen = MAIN_ROOT / 'generated' / tag
    ext = MAIN_ROOT / 'build' / 'extracted' / tag
    chk = CHECK / 'game'
    env = dict(os.environ, PATH=os.pathsep.join([str(out / 'llvm' / 'bin'), str(out / 'bin'), '/usr/bin', '/bin']))
    pgo_file = out / 'data' / f'pgo-{tag}.profdata'
    t0 = time.time()
    run([
        out / 'python' / 'bin' / 'python3', out / 'tools' / 'build_game.py',
        '--toolchain', out / 'llvm', '--cpu', cpu,
        '--sysroot', out / 'llvm' / 'sysroot',
        '--deps', out / 'runtime' / 'deps', '--runtime', out / 'runtime',
        '--runtime-lib', out / 'runtime' / ('libtotkrt-v2.a' if cpu == 'v2' else 'libtotkrt.a'),
        '--ninja', out / 'bin' / 'ninja', '--version', tag,
        '--gen', gen, '--out', chk,
        '--exefs', ext / 'exefs', '--romfs', ext / 'romfs', '--profile', chk / 'profile',
        *(['--pgo', pgo_file] if pgo_file.is_file() else []),
    ], env=env)
    print(f'prove: compiled in {time.time() - t0:.0f} s')
    shutil.copy2(out / 'bin' / 'libSDL3.so.0', chk / 'libSDL3.so.0')
    failed = []
    for probe in ('--selftest', *mr.PROBES):
        res = subprocess.run([str(chk / 'totk'), probe], cwd=chk, capture_output=True, text=True, timeout=900)
        tail = (res.stdout.strip().splitlines() or res.stderr.strip().splitlines() or [''])[-1]
        print(f'{probe}: exit {res.returncode}: {tail}')
        if res.returncode:
            failed.append(probe)
    if failed:
        sys.exit(f'probes failed: {failed}')


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--out', type=Path, required=True, help='output Linux release folder (replaced)')
    ap.add_argument('--appimage', type=Path, help='pack output folder as this AppImage')
    ap.add_argument('--no-pgo', action='store_true', help='omit PGO profiles')
    ap.add_argument('--prove', action='store_true', help='compile and probe an existing release folder')
    ap.add_argument('--cpu', choices=('v2', 'v3'), default='v3', help='CPU target for --prove')
    args = ap.parse_args(argv)

    out = args.out.resolve()
    if args.prove:
        prove(out, args.cpu)
        return 0

    if out.exists():
        shutil.rmtree(out)
    out.mkdir(parents=True)

    llvm = build_llvm(out)
    sysroot = full_sysroot()
    build_deps(out, llvm, sysroot)
    build_bin(out, llvm, sysroot)
    pgo_map = {} if args.no_pgo else mr.profiles()
    rtlib = runtime_lib(out, llvm, sysroot, pgo_map)
    build_sysroot(out, sysroot, used_sysroot_files(out, llvm, sysroot, rtlib))
    build_python(out)
    mr.build_sources(out, pgo_map)
    build_astcenc(out, llvm, sysroot)
    (out / 'VERSION').write_text(make_custom_setup.custom_version() + '\n', encoding='utf-8')
    collect_licenses(out, sysroot)
    license_texts.require_texts(out, 'linux')
    build_entry(out)
    mr.check_folder(out)
    check_glibc(out)
    check_programs(out)
    check_bundle(out)
    mr.sizes(out)
    if args.appimage:
        write_appimage(out, args.appimage.resolve())
    return 0


if __name__ == '__main__':
    sys.exit(main())
