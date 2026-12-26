"""Build and run tests/flags_check.c: the integer helpers of runtime/cpu_int.h against the definitions of the Arm manual,
and copies of the header with a planted fault, which each have to fail.

Usage: flags_check.py [--no-faults]
"""
import os
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tests' / 'diff'))
from common import MSYS_BIN, compiler  # noqa: E402

FAULTS = [   # what is broken, text, replacement
    ('HI ignores Z', 'nzcv >> 29 & 3) == 1', 'nzcv >> 29 & 1) == 1'),
    ('LS of an addition', 'holds = carry & !z', 'holds = carry | !z'),
    ('GT ignores Z', 'holds = (n == overflow) & !z', 'holds = n == overflow'),
    ('the opposite condition', 'return holds ^ (cc & 1);\n}', 'return holds;\n}'),
    ('N and Z swapped', '(uint64_t)n << 31 | (uint64_t)z << 30', '(uint64_t)z << 31 | (uint64_t)n << 30'),
    ('unsigned for signed', 'holds = (S)a >= (S)b', 'holds = a >= b'),
    ('CS of equal operands', 'holds = a >= b;', 'holds = a > b;'),
    ('MI of the operands', 'holds = difference < 0', 'holds = (S)a < (S)b'),
    ('carry out with a carry in', 'carry ? sum <= a : sum < a', 'sum < a'),
    ('overflow of an addition', 'sum < a, (S)((sum ^ a) & (sum ^ b)) < 0);                    \\', 'sum < a, (S)((sum ^ a) | (sum ^ b)) < 0);                    \\'),
    ('borrow', 'return a + (U)~b + (U)carry;', 'return a - b + (U)carry;'),
    ('division by zero', 'if (b + 1 < 2) return b & -a;', 'if (b + 1 < 2) return -a;'),
    ('clz of zero', '__builtin_clz(v) : 32', '__builtin_clz(v) : 31'),
    ('rev16', 'ROR32(__builtin_bswap32(v), 16)', '__builtin_bswap32(v)'),
]


def main():
    work = ROOT / 'build' / 'test' / 'flags'
    work.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ)
    if os.name == 'nt' and MSYS_BIN.exists():
        env['PATH'] = str(MSYS_BIN) + os.pathsep + env.get('PATH', '')
    header = (ROOT / 'runtime' / 'cpu_int.h').read_text('utf-8')

    def run(name, opt, change=None):
        """The test's result; change: (text, replacement) in a copy of the header."""
        folder = work / name
        folder.mkdir(exist_ok=True)
        if change:
            if header.count(change[0]) != 1:
                return 0, f'{change[0]!r} is not in the header once'
            for p in (ROOT / 'runtime').glob('*.h'):   # quoted includes look beside their own file first
                if p.name.startswith(('cpu', 'simd')):
                    shutil.copy(p, folder)
            (folder / 'cpu_int.h').write_text(header.replace(*change), 'utf-8')
        exe = folder / 'flags_check.exe'
        subprocess.run([compiler(), opt, '-fno-strict-aliasing', '-I', str(folder), '-I', str(ROOT / 'runtime'),
                        str(ROOT / 'tests' / 'flags_check.c'), '-o', str(exe)], env=env, check=True)
        p = subprocess.run([str(exe)], env=env, capture_output=True, text=True)
        return p.returncode, p.stdout

    bad = 0
    faults = [] if '--no-faults' in sys.argv else FAULTS
    with ThreadPoolExecutor(4) as pool:
        for opt, (code, out) in zip(('-O0', '-O1', '-O2'), pool.map(lambda o: run('plain' + o, o), ('-O0', '-O1', '-O2'))):
            print(f'{opt}: {out}', end='')
            bad |= code != 0
        for (what, *_), (code, out) in zip(faults, pool.map(lambda f: run(f'fault{f[0]}', '-O1', f[1][1:]), enumerate(faults))):
            if not code:
                print(f'fault not noticed: {what} {out}')
                bad = 1
    print(f'{len(faults)} planted faults')
    return bad


if __name__ == '__main__':
    sys.exit(main())
