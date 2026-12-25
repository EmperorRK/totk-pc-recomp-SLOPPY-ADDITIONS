"""Build tests/house_flow_check.c with runtime/house_flow.c and run it on the Dream Home shop's event files.

The files come from the player's game: Event/EventFlow/Npc_AncientAssistant003.110.bfevfl.zs and the one without .110,
with the zstd compression removed (for example `tkvsc export <path> --decompress`). They stay under build/; none is in
the repository.

Usage: house_flow_check.py [--cc CLANG] [--sanitize] FILE.bfevfl [...]
"""
import argparse
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tests' / 'diff'))
from common import MSYS_BIN, compiler  # noqa: E402


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--cc')
    ap.add_argument('--sanitize', action='store_true', help='build with the address and undefined behaviour sanitizers')
    ap.add_argument('files', nargs='+')
    a = ap.parse_args()
    work = ROOT / 'build' / 'test' / 'house_flow'
    work.mkdir(parents=True, exist_ok=True)
    exe = work / ('house_flow_check.exe' if os.name == 'nt' else 'house_flow_check')
    env = dict(os.environ)
    if os.name == 'nt' and MSYS_BIN.exists():
        env['PATH'] = str(MSYS_BIN) + os.pathsep + env.get('PATH', '')
    subprocess.check_call([a.cc or compiler(), '-O1', '-g', '-Wall', '-Wextra',
                           *(['-fsanitize=address,undefined', '-fno-sanitize-recover=all'] if a.sanitize else []), '-I', str(ROOT / 'runtime'),
                           str(ROOT / 'tests' / 'house_flow_check.c'), str(ROOT / 'runtime' / 'house_flow.c'),
                           '-lm', '-o', str(exe)], env=env)
    return subprocess.run([str(exe), *a.files], env=env).returncode


if __name__ == '__main__':
    sys.exit(main())
