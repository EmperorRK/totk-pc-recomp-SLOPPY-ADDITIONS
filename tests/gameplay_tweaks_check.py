"""The mouse wheel and A / D while playing (runtime/gameplay_tweaks.c) against a pretended game: which taps and stick
pushes reach the pad, frame by frame.

    python tests/gameplay_tweaks_check.py --cc path/to/clang [--old <folder>] [--mutants]

--old compares it with the gameplay_tweaks.c of another folder over a random player; --mutants plants faults, each of
which the scenes must find.
"""
import argparse
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
RT = ROOT / 'runtime'
MUTANTS = [
    ('tap.beat = 4', 'tap.beat = 3'),
    ('if (!busy || had_r < tap.r_down) return;', 'if (!busy) return;'),
    ('forward ? B_DOWN : B_UP) : ON(', 'forward ? B_UP : B_DOWN) : ON('),
    ('zoom *= 0.78', 'zoom *= 0.88'),
    ('ms >= 42', 'ms >= 62'),
    ('case INPUT_CAM_UNCLASSIFIED: case INPUT_CAM_MENU_WHEEL: return strip.state != CLOSED;', ''),
    ('pad & ON(B_B) || ', ''),
    ('*is_taken = *key && (*is_taken || used);', '*is_taken = *key && used;'),
    ('if (takes) strip.take = 1;', ''),
    ('s->part -= whole;', 's->part = 0;'),
    ('!(b & ON(B_L)) && (b & DPAD', '(b & DPAD'),
]


def build(cc, source, folder, *flags):
    folder.mkdir(parents=True, exist_ok=True)
    exe = folder / 'check.exe'
    subprocess.run([cc, '-std=gnu11', '-O1', '-Wall', '-Wextra', '-Werror', '-Wno-unused-function', *flags, '-I', str(RT),
                    str(ROOT / 'tests/gameplay_tweaks_check.c'), str(source), '-lm', '-o', str(exe)], check=True)
    return exe


def run(exe, *args):
    return subprocess.run([str(exe), *args], capture_output=True, text=True, timeout=60)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--cc', required=True)
    ap.add_argument('--old', type=Path)
    ap.add_argument('--mutants', action='store_true')
    a = ap.parse_args()
    bad = 0
    with tempfile.TemporaryDirectory(prefix='tweaks-') as temp, ThreadPoolExecutor(4) as pool:
        t = Path(temp)
        exe = build(a.cc, RT / 'gameplay_tweaks.c', t / 'new')
        r = run(exe)
        print(r.stdout.strip() or f'exit {r.returncode}')
        bad += r.returncode != 0
        if a.old:
            old = build(a.cc, a.old / 'gameplay_tweaks.c', t / 'old')
            def same(seed):
                x, y = (run(e, seed).stdout.split('\n') for e in (old, exe))
                return len(x) > 200000 and next((i for i, (p, q) in enumerate(zip(x, y)) if p != q), None), x, y
            for seed, (at, x, y) in zip('1234', pool.map(same, '1234')):
                bad += at is not None
                print(f'player {seed}:', 'the same' if at is None else f'frame {at}: {x[at]}, now {y[at]}')
        if a.mutants:
            text = (RT / 'gameplay_tweaks.c').read_text(encoding='utf-8')

            def found(i):
                good, fault = MUTANTS[i]
                assert text.count(good) == 1, good
                (t / f'{i}.c').write_text(text.replace(good, fault), encoding='utf-8')
                return run(build(a.cc, t / f'{i}.c', t / str(i), '-w')).returncode != 0
            for i, ok in enumerate(pool.map(found, range(len(MUTANTS)))):
                bad += not ok
                print(f'planted fault {i + 1}:', 'found' if ok else 'NOT FOUND: ' + MUTANTS[i][0])
    return bad != 0


if __name__ == '__main__':
    sys.exit(main())
