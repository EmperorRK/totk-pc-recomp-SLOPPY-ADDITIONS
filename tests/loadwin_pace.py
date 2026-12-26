"""The loading window's clock and hearts through made-up starts: every kind of start after every other (tests/loadwin_pace.c
says what the player must see).

    python tests/loadwin_pace.py --cc path/to/clang [--csv FOLDER]

--csv keeps what was shown in each start (time, share, shown, quarters, part, left), to compare two versions.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
KINDS = ['warm', 'cold', 'pipes', 'slowgame', 'slow4']    # of STARTS in loadwin_pace.c


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--cc', default=shutil.which('clang') or r'C:\msys64\ucrt64\bin\clang.exe')
    parser.add_argument('--csv', type=Path)
    args = parser.parse_args()
    if args.csv:
        args.csv.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='totk-loadwin-') as folder:
        exe = Path(folder) / 'pace.exe'
        subprocess.run([args.cc, '-std=gnu17', '-O2', '-Wall', '-Wextra', '-Werror', '-I', str(ROOT / 'runtime'), str(Path(__file__).with_suffix('.c')),
                        *(str(ROOT / 'runtime' / name) for name in ('start_clock.c', 'hearts.c')), '-lm', '-o', str(exe)], check=True)

        def after(pair):
            before, start = pair
            trace = [str(args.csv / f'{before}_{start}.csv')] if args.csv else []
            return subprocess.run([str(exe), before, start, *trace], capture_output=True, text=True)
        with ThreadPoolExecutor(min(6, os.cpu_count() or 1)) as pool:
            done = list(pool.map(after, [(before, start) for before in ('none', *KINDS) for start in KINDS]))
    wrong = [run.stdout or f'exit {run.returncode}: {run.args}' for run in done if run.returncode]
    print(''.join(wrong))
    print(f'loadwin_pace: {len(done)} starts, {len(wrong)} wrong')
    raise SystemExit(bool(wrong))


if __name__ == '__main__':
    main()
