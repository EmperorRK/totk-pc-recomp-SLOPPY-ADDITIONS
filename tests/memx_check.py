"""runtime/memx.h, the inline compares and copies of the replay, against memcmp and memcpy.

Usage: memx_check.py [--cc CLANG] [--time] [--source FILE]
Versions of the header with a planted fault each have to fail. --time prints nanoseconds per call instead.
"""
import argparse
import os
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
FAULTS = {
    'the end of long ones not compared': ('n - 128, n - 96, n - 64, n - 32)', 'n - 128, n - 96, n - 64, n - 64)'),
    'the last whole step skipped': ('at < n - 128; at += 128', 'at + 128 < n - 128; at += 128'),
    'a gap between 64 and 128': ('0, 32, n - 64, n - 32)', '0, 32, n - 32, n - 32)'),
    'only the first block of short ones': ('MEMX_AT(const T, a, MEMX_LAST(T, n)) ^', 'MEMX_AT(const T, b, MEMX_LAST(T, n)) ^'),
    'a length of one counts as empty': ('if ((n) >= 1) ends(MemxBlock1, )', ''),
    'copy: a step too few': ('at < n - 64; at += 64', 'at + 64 < n - 64; at += 64'),
    'copy: the last block lost': ('= before_last, MEMX_AT(MemxBlock32, to, n - 32) = last;', '= before_last, (void)last;'),
    'copy: one block too many': ('at < n - 64; at += 64', 'at < n; at += 64'),
}


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--cc', default=os.environ.get('CC', 'clang'))
    ap.add_argument('--time', action='store_true')
    ap.add_argument('--source', type=Path, default=ROOT / 'runtime' / 'memx.h')
    a = ap.parse_args()
    text = a.source.read_text('utf-8')
    parent = Path(tempfile.gettempdir()) / 'totk-tests'   # as in platform_test.py
    parent.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(dir=parent, ignore_cleanup_errors=True) as work:
        def run(name, source, level, *args):
            header, exe = Path(work) / f'{name}.h', Path(work) / f'{name}-{level}.exe'
            header.write_text(source, 'utf-8')
            subprocess.run([a.cc, '-O2', '-Wall', '-Wextra', '-Werror', '-fno-strict-aliasing', f'-march=x86-64-{level}', '-std=gnu11',
                            f'-DMEMX_H="{header.as_posix()}"', str(ROOT / 'tests' / 'memx_check.c'), '-o', str(exe)], check=True)
            return subprocess.run([str(exe), *args], capture_output=True, text=True)

        if a.time:
            print(run('memx', text, 'v3', 'time').stdout, end='')
            return 0

        def fault(item):
            n, (name, (old, new)) = item
            if old not in text:
                return f'{name}: its line is not in the file'
            return None if run(f'fault{n}', text.replace(old, new), 'v3').returncode else f'{name}: not noticed'

        with ThreadPoolExecutor(4) as pool:
            runs = list(pool.map(lambda level: run(f'memx{level}', text, level), ('v3', 'v2')))
            missed = [m for m in pool.map(fault, enumerate(FAULTS.items())) if m]
        for r in runs:
            print(r.stdout, end='')
        print(f'{len(FAULTS) - len(missed)} of {len(FAULTS)} planted faults noticed')
        print(*missed, sep='\n')
        return int(any(r.returncode for r in runs) or bool(missed))


if __name__ == '__main__':
    sys.exit(main())
