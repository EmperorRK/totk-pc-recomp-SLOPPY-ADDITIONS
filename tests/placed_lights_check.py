"""Build and run tests/placed_lights_check.c (the placed lights without the game or a GPU).

    python tests/placed_lights_check.py [--cc <clang>] [--deps <Vulkan and VMA headers>]
"""
import argparse
import os
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def build(cc, deps, out):
    exe = Path(out) / ('placed_lights_check' + ('.exe' if os.name == 'nt' else ''))
    include = Path(deps) / 'include'
    subprocess.run([cc, '-std=gnu17', '-O1', '-Wall', '-fno-strict-aliasing', '-march=x86-64-v3', f'-I{ROOT / "runtime"}',
                    f'-I{include}', f'-I{include / "vma"}', str(ROOT / 'tests' / 'placed_lights_check.c'), '-o', str(exe),
                    *([] if os.name == 'nt' else ['-lm'])], check=True)
    return exe


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--cc', default='C:/msys64/ucrt64/bin/clang.exe')
    ap.add_argument('--deps', default='C:/msys64/ucrt64')
    a = ap.parse_args()
    with tempfile.TemporaryDirectory() as d:
        subprocess.run([str(build(a.cc, a.deps, d))], check=True, timeout=30, cwd=d)


if __name__ == '__main__':
    main()
