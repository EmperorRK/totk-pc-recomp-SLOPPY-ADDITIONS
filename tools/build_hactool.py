"""Build hactool, the program that unpacks the game's NCA files, from SciresM/hactool plus the patches in tools/hactool.

    python tools/build_hactool.py [--src DIR] [--out DIR] [--cc COMMAND]

The sources go to toolchain/src/hactool, where local changes are thrown away on every run; the program and its licence
go to toolchain/hactool, where tools/extract.py and tools/make_release.py look for them. Windows builds with the gcc and
make of MSYS2 UCRT64, Linux with the system's (docs/building.md).
"""
import argparse
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
REPOSITORY = 'https://github.com/SciresM/hactool.git'
COMMIT = '1d64a83450e025622f3468c28fc4164dad2c5ef6'
PATCHES = [ROOT / 'tools' / 'hactool' / f'{name}.patch' for name in ('portable', 'unicode', 'mbedtls-asm-clobbers')]
WINDOWS = os.name == 'nt'
PROGRAM = 'hactool.exe' if WINDOWS else 'hactool'
MSYS_SHELL = Path(r'C:\msys64\usr\bin\bash.exe')


def git(folder, *args):
    return subprocess.run(['git', '-C', str(folder), *args], check=True, capture_output=True, text=True).stdout.strip()


def fetch_sources(folder):
    """The pinned commit with our patches and nothing else in folder."""
    if not (folder / '.git').is_dir():
        folder.mkdir(parents=True, exist_ok=True)
        git(folder, 'init', '-q')
    try:
        git(folder, 'cat-file', '-e', f'{COMMIT}^{{commit}}')
    except subprocess.CalledProcessError:
        git(folder, 'fetch', '-q', '--depth', '1', REPOSITORY, COMMIT)
    git(folder, 'checkout', '-q', '--force', '--detach', COMMIT)
    git(folder, 'clean', '-qfdx')
    git(folder, 'apply', '--whitespace=nowarn', *map(str, PATCHES))


def write_config(folder, compiler):
    """config.mk, which hactool's makefile reads and its repository leaves to the builder."""
    libraries = '-lmbedtls -lmbedx509 -lmbedcrypto' + (' -static' if WINDOWS else '')
    config = {'CC': compiler, 'EXEEXT': '.exe' if WINDOWS else '',
              'CFLAGS': '-O2 -Wall -Wextra -pedantic -std=gnu11', 'LDFLAGS': libraries}
    (folder / 'config.mk').write_text(''.join(f'{k} = {v}\n' for k, v in config.items()), encoding='utf-8', newline='\n')


def run_make(folder, compiler):
    command = ['make', f'-j{os.cpu_count() or 4}']
    env = dict(os.environ)
    if WINDOWS:
        command = [str(MSYS_SHELL), '-lc', ' '.join(command)]
        env |= {'MSYSTEM': 'UCRT64', 'CHERE_INVOKING': '1'}   # its shell with the UCRT64 tools, in this folder
    elif compiler:
        command.append(f'CC={compiler}')   # the bundled mbedtls has a makefile of its own that never sees config.mk
    log = folder / 'build.log'
    with log.open('wb') as out:
        failed = subprocess.run(command, cwd=folder, env=env, stdout=out, stderr=subprocess.STDOUT).returncode
    if failed:
        sys.exit(f'make failed with code {failed}, see {log}')


def starts(program):
    """Whether the program prints its banner. It reads the key file in the home folder first and gives up on a bad one,
    so it gets an empty home: the program is tested here, not the keys of whoever builds it."""
    with tempfile.TemporaryDirectory() as home:
        env = dict(os.environ, HOME=home, USERPROFILE=home)
        done = subprocess.run([str(program)], capture_output=True, text=True, env=env)
    return 'hactool (c) SciresM' in done.stdout + done.stderr


def main():
    ap = argparse.ArgumentParser(description='Build hactool.')
    ap.add_argument('--src', type=Path, default=ROOT / 'toolchain' / 'src' / 'hactool', help='where the sources go')
    ap.add_argument('--out', type=Path, default=ROOT / 'toolchain' / 'hactool', help='where the program goes')
    ap.add_argument('--cc', help='Linux: the compiler with its options, for example "clang --sysroot=DIR"')
    args = ap.parse_args()
    if WINDOWS and not MSYS_SHELL.is_file():
        sys.exit(f'no {MSYS_SHELL}: install MSYS2 with gcc and make for UCRT64 (docs/building.md)')
    if not WINDOWS and not (shutil.which('make') and (args.cc or shutil.which('cc'))):
        sys.exit('make or a C compiler is missing (docs/building.md)')

    sources, out = args.src.resolve(), args.out.resolve()
    fetch_sources(sources)
    write_config(sources, args.cc or ('gcc' if WINDOWS else 'cc'))
    run_make(sources, args.cc)
    out.mkdir(parents=True, exist_ok=True)
    for name in (PROGRAM, 'LICENSE'):
        shutil.copy2(sources / name, out / name)
    if not starts(out / PROGRAM):
        sys.exit(f'{out / PROGRAM} was built but does not start')
    print(f'{out / PROGRAM}: hactool {COMMIT[:7]} with {len(PATCHES)} patches')


if __name__ == '__main__':
    main()
