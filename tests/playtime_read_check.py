"""Check playtime preservation with real platform I/O and a Windows sharing lock."""
import argparse
from pathlib import Path
import subprocess
import tempfile

import platform_layer


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cc', required=True)
    parser.add_argument('--deps', type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='totk-playtime-') as temp:
        folder = Path(temp)
        extra = ['-I', args.deps / 'include', '-L', args.deps / 'lib'] if args.deps else ()
        exe = platform_layer.build(args.cc, Path(__file__).with_suffix('.c'), folder, extra)
        subprocess.run([str(exe), str(folder / 'data')], check=True, timeout=30)


if __name__ == '__main__':
    main()
