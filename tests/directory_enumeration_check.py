"""Checks that plat_fs_list reports a folder listing that breaks off part way. No game data.

python tests/directory_enumeration_check.py --cc clang
"""
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

import platform_layer

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cc', required=True)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='totk-dir-list-') as temp:
        folder = Path(temp)
        exe = platform_layer.build(args.cc, ROOT / 'tests/directory_enumeration_check.c', folder, without=('file',))
        data = folder / 'data'
        data.mkdir()
        return subprocess.run([str(exe), str(data)], timeout=60).returncode


if __name__ == '__main__':
    sys.exit(main())
