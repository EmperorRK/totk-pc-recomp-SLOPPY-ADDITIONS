"""Build tests/loadwin_pace.c and run the loading window's clock and hearts through every pair of made-up starts.

    python tests/loadwin_pace.py [--cc path/to/clang] [--csv DIR]

--csv writes each pair's trace (t, share, shown, quarters, part, left), to compare two versions.
"""
import argparse
import os
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MSYS_BIN = Path(r'C:\msys64\ucrt64\bin')
STARTS = ['warm', 'cold', 'pipes', 'slowgame', 'slow4']


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--cc', help='clang (default: from MSYS2 UCRT64 or PATH)')
    ap.add_argument('--csv', type=Path, help='folder for the traces')
    args = ap.parse_args()
    env = dict(os.environ)
    if MSYS_BIN.exists():
        env['PATH'] = str(MSYS_BIN) + os.pathsep + env.get('PATH', '')
    cc = args.cc or shutil.which('clang', path=env['PATH'])
    if not cc:
        print('loadwin_pace: no clang')
        return 1
    work = ROOT / 'build' / 'test' / 'loadwin'
    work.mkdir(parents=True, exist_ok=True)
    exe = work / 'loadwin_pace.exe'
    sources = [ROOT / 'tests/loadwin_pace.c', ROOT / 'runtime/start_clock.c', ROOT / 'runtime/hearts.c']
    subprocess.check_call([cc, '-std=gnu17', '-O2', '-Wall', '-Wextra', '-Werror', '-I', str(ROOT / 'runtime'),
                           *map(str, sources), '-o', str(exe), *([] if os.name == 'nt' else ['-lm'])], env=env)
    if args.csv:
        args.csv.mkdir(parents=True, exist_ok=True)
    pairs = [(a, b) for a in ['none', *STARTS] for b in STARTS]
    with ThreadPoolExecutor(6) as pool:
        runs = list(pool.map(lambda p: subprocess.run([str(exe), *p, *([str(args.csv / f'{p[0]}_{p[1]}.csv')] if args.csv else [])],
                                                      env=env, capture_output=True, text=True), pairs))
    for r in runs:
        print(r.stdout, end='')
    failed = sum(r.returncode != 0 for r in runs)
    print(f'loadwin_pace: {len(pairs) - failed} of {len(pairs)} pairs ok')
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
