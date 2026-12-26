"""runtime/fma.c, the software FMA of x86-64-v2 builds, against the CPU's own (needs a CPU with FMA3).

Usage: fma_check.py [--cc CLANG] [--cases N] [--time] [--no-faults] [--source FILE]
--source compares another version of the file. Unless --no-faults, versions with a planted fault each have to fail.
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
    'double rounding to nearest': ('== ROUND_NEAREST) {\n        double b_part', '== 9) {\n        double b_part'),
    'round to odd the wrong way': ('(lost > 0) == (sum > 0)', '(lost > 0) != (sum > 0)'),
    'sticky bit lost': (' | (kept << n != v)', ''),
    'low half lost': ('high |= low != 0;', ''),
    'halving loses the last bit': ('high >> 1 | (high & 1)', 'high >> 1'),
    'the quick end passes infinity': ('biased > 2046', 'biased > 2047'),
    'ties away from zero': ('rounded &= ~1ull', 'rounded += 0'),
    'down and up swapped': ('sign ? ROUND_DOWN : ROUND_UP', 'sign ? ROUND_UP : ROUND_DOWN'),
    'overflow always infinite': (' - (round == 0)', ''),
    'zero of a cancelled sum': ('== ROUND_DOWN ? -0.0 : 0.0', '== ROUND_DOWN ? 0.0 : 0.0'),
    'tiny before rounding': ('biased == 0 && m > UINT64_MAX - round', '0'),
    'DAZ ignored': ('csr & MXCSR_DAZ ? 1ull << 52 : 1', '1'),
    'FTZ ignored': ('csr & MXCSR_FTZ && ', '0 && '),
}


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--cc', default=os.environ.get('CC', 'clang'))
    ap.add_argument('--cases', type=int, default=1000000)
    ap.add_argument('--time', action='store_true')
    ap.add_argument('--no-faults', action='store_true')
    ap.add_argument('--source', type=Path, default=ROOT / 'runtime' / 'fma.c')
    a = ap.parse_args()
    text = a.source.read_text('utf-8')
    parent = Path(tempfile.gettempdir()) / 'totk-tests'   # as in platform_test.py
    parent.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(dir=parent) as work:
        def build(name, source):
            path = Path(work) / f'{name}.c'
            path.write_text(source, 'utf-8')
            exe = path.with_suffix('.exe')
            subprocess.run([a.cc, '-O2', '-Wall', '-Wextra', '-Werror', '-march=x86-64-v2', '-std=gnu11',
                            f'-DFMA_C="{path.as_posix()}"', str(ROOT / 'tests' / 'fma_check.c'), '-o', str(exe)], check=True)
            return exe

        def run(exe, seed, *more):
            return subprocess.run([str(exe), str(a.cases // 4), str(seed), *more], capture_output=True, text=True)

        def fault(item):
            n, (name, (old, new)) = item
            if text.count(old) != 1:
                return f'{name}: its line is not in the file once'
            return None if run(build(f'fault{n}', text.replace(old, new)), 1).returncode else f'{name}: not noticed'

        exe = build('fma', text)
        with ThreadPoolExecutor(4) as pool:
            runs = list(pool.map(lambda seed: run(exe, seed), range(4)))
            missed = [] if a.no_faults else [m for m in pool.map(fault, enumerate(FAULTS.items())) if m]
        for r in runs:
            print(r.stdout, end='')
        if a.time:
            print(run(exe, 9, 'time').stdout.splitlines()[-1])
    if not a.no_faults:
        print(f'{len(FAULTS) - len(missed)} of {len(FAULTS)} planted faults noticed')
        print(*missed, sep='\n')
    sys.exit(any(r.returncode for r in runs) or bool(missed))


if __name__ == '__main__':
    main()
