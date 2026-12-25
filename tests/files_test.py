"""Builds and runs the unit tests of the file system modules (runtime/restbl.c, sarc.c, ...), all at once.

    python tests/files_test.py --cc <clang> [--deps <folder with include/zstd.h and lib/libzstd.a>] [name ...]

They need no game files. With --module <file.c> --use <copy.c> a changed copy is built in place of a module, to see
that a planted fault is caught; --objects <folder> then keeps the other modules compiled between runs. --deps defaults to the compiler's own folders, then to deps/ as the build uses it.
"""
import argparse
import os
import shutil
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
WIN = os.name == 'nt'
# test: the modules it is built with (below runtime/), whether it needs the platform layer
TESTS = {
    'restbl': (['restbl.c', 'sarc.c'], False),
    'rom_index': (['rom_index.c'], False),
    'overlay': (['overlay.c', 'rom_index.c'], False),
    'rom_start': (['fs_mount.c', 'rom_files.c', 'rom_mods.c', 'rom_sizes.c', 'rom_patches.c', 'overlay.c', 'rom_index.c', 'restbl.c', 'sarc.c',
                   'sha256.c'], True),
    'guest_zstd': (['guest_zstd.c'], True),
    'fs_table': (['fs_table.c'], True),
    'fs_mount': (['fs_mount.c'], True),
    'fs_fail': (['fs_fail.c'], True),
    'fs_host': (['fs_table.c', 'fs_mount.c', 'sha256.c', 'dirtree.c', 'save_backup.c', 'save_store.c', 'save_live.c'], True),
    'dirtree': (['sha256.c'], True),
    'save_backup': (['sha256.c', 'dirtree.c'], True),
    'save_store': (['sha256.c'], True),
    'save_live': (['sha256.c', 'dirtree.c', 'save_backup.c', 'save_store.c'], True),
}


def compiled(base, source, folder):
    """The object file of a module, from an earlier run or made now."""
    out = folder / f'{source.stem}.o'
    if not out.exists():
        part = folder / f'{source.stem}.{os.getpid()}.part'
        subprocess.run([str(c) for c in [*base, '-c', source, '-o', part]], check=True, capture_output=True)
        try:
            os.replace(part, out)
        except PermissionError:   # another run made it meanwhile and is reading it
            part.unlink()
    return out


def run(name, a, folder):
    modules, platform = TESTS[name]
    sources = [a.use if m == a.module else ROOT / 'runtime' / m for m in modules]
    if platform:
        sources += [ROOT / 'runtime/platform' / f for f in ('common.c', 'win32.c' if WIN else 'linux.c')]
    if platform and not WIN:   # linux.c asks for a setting in a call no test makes; a test with settings has its own cfg_bool
        weak = Path(folder) / f'{name}_cfg.c'
        weak.write_text('__attribute__((weak)) int cfg_bool(const char *k) { (void)k; return 0; }\n')
        sources.append(weak)
    if a.module and a.module not in modules:   # a test that includes the module itself finds the copy first
        shutil.copy(a.use, Path(folder) / a.module)
    exe = Path(folder) / f'{name}_test{".exe" if WIN else ""}'
    base = [a.cc, '-std=gnu17', '-O1', '-g', '-Wall', '-fno-strict-aliasing', '-march=x86-64-v3', '-D_WIN32_WINNT=0x0A00',
           f'-I{folder}', f'-I{ROOT / "runtime"}', f'-I{ROOT / "tests"}']
    if a.deps:
        base += [f'-I{a.deps / "include"}']
    if a.objects:
        sources = [m if m == a.use else compiled(base, m, a.objects) for m in sources]
    cmd = [*base, ROOT / 'tests' / f'{name}_test.c', *sources, '-o', exe] + ([f'-L{a.deps / "lib"}'] if a.deps else [])
    cmd += ['-lzstd', '-lpthread'] + (['-lwinmm', '-lbcrypt', '-static'] if WIN else ['-lm'])
    built = subprocess.run([str(c) for c in cmd], capture_output=True, text=True)
    if built.returncode:
        return 2, f'{name}: not built\n{built.stderr[-3000:]}'
    try:
        r = subprocess.run([str(exe)], capture_output=True, text=True, timeout=a.limit, cwd=folder)
    except subprocess.TimeoutExpired:
        return 1, f'{name}: still running after {a.limit} s'
    return int(r.returncode != 0), (r.stdout + r.stderr + built.stderr).strip() + (f'\n{name}: exit {r.returncode}' if r.returncode else '')


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('names', nargs='*')
    ap.add_argument('--cc', default='clang')
    ap.add_argument('--deps', type=Path, default=Path(os.environ['TOTK_DEPS']) if 'TOTK_DEPS' in os.environ else None)
    ap.add_argument('--limit', type=int, default=120, help='seconds a test may run')
    ap.add_argument('--module')
    ap.add_argument('--objects', type=Path)
    ap.add_argument('--use', type=Path)
    a = ap.parse_args()
    if a.deps is None and (ROOT / 'deps/include/zstd.h').exists():
        a.deps = ROOT / 'deps'
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as folder, ThreadPoolExecutor(8) as pool:
        results = list(pool.map(lambda n: run(n, a, folder), a.names or TESTS))
    print('\n'.join(text for _, text in results))
    return max(code for code, _ in results)


if __name__ == '__main__':
    sys.exit(main())
