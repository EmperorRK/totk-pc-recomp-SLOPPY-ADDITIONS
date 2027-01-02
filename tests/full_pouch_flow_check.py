"""Build tests/full_pouch_flow_check.c with runtime/full_pouch_flow.c and run it on the game's pick-up event.

The file comes from the player's game: Event/EventFlow/DmF_SY_Get.bfevfl.zs with the zstd compression removed (for
example `tkvsc export <path> --decompress`). It stays under build/; it is not in the repository.

Usage: full_pouch_flow_check.py [--cc CLANG] [--sanitize] FILE.bfevfl [...]
"""
import argparse
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tests' / 'diff'))
from common import compiler, compiler_env  # noqa: E402


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--cc')
    ap.add_argument('--sanitize', action='store_true', help='build with the address and undefined behaviour sanitizers')
    ap.add_argument('files', nargs='+')
    a = ap.parse_args()
    work = ROOT / 'build' / 'test' / 'full_pouch_flow'
    work.mkdir(parents=True, exist_ok=True)
    exe = work / ('full_pouch_flow_check.exe' if os.name == 'nt' else 'full_pouch_flow_check')
    env = compiler_env()
    subprocess.check_call([a.cc or compiler(), '-O1', '-g', '-Wall', '-Wextra',
                           *(['-fsanitize=address,undefined', '-fno-sanitize-recover=all'] if a.sanitize else []), '-I', str(ROOT / 'runtime'),
                           str(ROOT / 'tests' / 'full_pouch_flow_check.c'), str(ROOT / 'runtime' / 'full_pouch_flow.c'),
                           '-lm', '-o', str(exe)], env=env)
    return subprocess.run([str(exe), *a.files], env=env).returncode


if __name__ == '__main__':
    sys.exit(main())
