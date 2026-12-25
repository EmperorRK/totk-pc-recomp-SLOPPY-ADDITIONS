"""Measures one switch against itself inside single runs of the game: a warm-up, then pairs of runs whose sides
alternate A B B A and B A A B (TOTK_AB, runtime/perf.c rt_ab), then tools/ab_summary.py over the pairs.

    python tools/ab_series.py <build dir> --save <backup> --script <input.txt> --seconds S --switch <NAME>
                              [--pairs 2] [--block 2] [--env K=V ...] [--out <dir>] [--tag <name>] [--affinity FF]

TOTK_<NAME> must take the value `ab`. Both sides then share one exe and one launch, so the difference between launches
cannot hide the effect. A route puts its heavy moments into the same blocks every time; the second run of a pair has
the sides swapped there, and the mean of the two cancels it.

Every run is a tools/run_game.py --quiet launch: 1920x1080, no frame limit that matters, no vertical sync, and only the
logical processors in --affinity (a hex mask; FF is the first four cores of a processor with two threads per core).
"""
import argparse
import ctypes
import os
import subprocess
import sys
from pathlib import Path

TOOLS = Path(__file__).resolve().parent
RUN_ENV = {'TOTK_OUTPUT_RES': '1920x1080', 'TOTK_FPS_LIMIT': '240', 'TOTK_FULLSCREEN': '0',
           'TOTK_VK_PRESENT': 'immediate', 'TOTK_TRACE': 'perf', 'TOTK_BACKGROUND_WINDOW': '1',
           'TOTK_ASSUME_FOCUS': '1'}


def limit_processors(mask):
    """Keeps this process to the processors in mask. The runs are its children and inherit the limit."""
    if os.name != 'nt':
        os.sched_setaffinity(0, {i for i in range(mask.bit_length()) if mask >> i & 1})
        return
    kernel32 = ctypes.WinDLL('kernel32', use_last_error=True)
    kernel32.GetCurrentProcess.restype = ctypes.c_void_p
    kernel32.SetProcessAffinityMask.argtypes = (ctypes.c_void_p, ctypes.c_size_t)
    if not kernel32.SetProcessAffinityMask(kernel32.GetCurrentProcess(), mask):
        sys.exit(f'--affinity {mask:X}: {ctypes.WinError(ctypes.get_last_error()).strerror}')


def run_command(a, log, tag, order):
    """The run_game.py command of one run."""
    env = [f'{k}={v}' for k, v in RUN_ENV.items()] + a.env
    env += [f'TOTK_{a.switch}=ab', f'TOTK_AB={a.block:g}'] + ([f'TOTK_AB_ORDER={order}'] if order else [])
    command = [sys.executable, TOOLS / 'run_game.py', a.build, '--save', a.save, '--script', a.script,
               '--seconds', a.seconds, '--quiet', '--tag', tag, '--log', log]
    for assignment in env:
        command += ['--env', assignment]
    return [str(part) for part in command]


def plan(a):
    """(tag, order) of every run; the warm-up fills the caches and is not measured."""
    warmup = [] if a.no_warmup else [(f'{a.tag}-warm', None)]
    pairs = [run for i in range(1, a.pairs + 1) for run in ((f'{a.tag}-{i}-abba', None), (f'{a.tag}-{i}-baab', 'baab'))]
    return warmup, pairs


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('build', type=Path)
    ap.add_argument('--save', required=True, help='a folder of build/save-backup')
    ap.add_argument('--script', type=Path, required=True, help='input recording of the route')
    ap.add_argument('--seconds', type=float, required=True, help='length of a run, seconds of world clock')
    ap.add_argument('--switch', required=True, help='the switch: TOTK_<NAME> is set to ab')
    ap.add_argument('--pairs', type=int, default=2)
    ap.add_argument('--block', type=float, default=2, help='length of a side, seconds of world clock')
    ap.add_argument('--env', action='append', default=[], metavar='K=V', help='more environment for every run')
    ap.add_argument('--out', type=Path, help='folder of the logs (default <build>/logs/ab-<tag>)')
    ap.add_argument('--tag', default='ab')
    ap.add_argument('--affinity', type=lambda text: int(text, 16), default=0xFF, metavar='HEX')
    ap.add_argument('--skip', type=float, default=3, help='seconds after the load that do not count')
    ap.add_argument('--no-warmup', action='store_true')
    a = ap.parse_args()
    a.script = a.script.resolve()
    out = (a.out or a.build / 'logs' / f'ab-{a.tag}').resolve()
    out.mkdir(parents=True, exist_ok=True)
    limit_processors(a.affinity)

    warmup, pairs = plan(a)
    for tag, order in warmup + pairs:
        print(f'{tag}: start', flush=True)
        code = subprocess.call(run_command(a, out / f'{tag}.log', tag, order))
        print(f'{tag}: rc={code}', flush=True)
    logs = [str(out / f'{tag}.log') for tag, _ in pairs]
    return subprocess.call([sys.executable, str(TOOLS / 'ab_summary.py'), '--skip', str(a.skip), *logs])


if __name__ == '__main__':
    sys.exit(main())
