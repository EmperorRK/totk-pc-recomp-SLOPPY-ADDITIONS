"""Checks that plat_fs_list reports a folder listing that breaks off part way. No game data.

python tests/directory_enumeration_check.py --cc clang
"""
import argparse
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cc', required=True)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='totk-dir-list-') as temp:
        folder = Path(temp)
        exe = folder / ('check.exe' if os.name == 'nt' else 'check')
        libs = ['-lbcrypt', '-lpsapi', '-luser32', '-lwinmm', '-lole32', '-lshell32', '-luuid'] if os.name == 'nt' else ['-lpthread', '-ldl', '-lm']
        subprocess.run([args.cc, '-O2', '-march=x86-64-v3', '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
                        *(['-D_WIN32_WINNT=0x0A00'] if os.name == 'nt' else []), '-I', str(ROOT / 'runtime'),
                        str(ROOT / 'tests/directory_enumeration_check.c'), str(ROOT / 'runtime/platform/common.c'), '-o', str(exe), *libs], check=True)
        data = folder / 'data'
        data.mkdir()
        return subprocess.run([str(exe), str(data)], timeout=60).returncode


if __name__ == '__main__':
    sys.exit(main())
