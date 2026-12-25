"""Check Linux generator-child reaping with real processes and synthetic marker files.

python3 tests/linux_spawn_reap_check.py [--cc clang]
No game, graphical window or external service is started.
"""
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

import platform_layer


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cc', default='clang')
    args = parser.parse_args()
    if not sys.platform.startswith('linux'):
        print('SKIP: Linux child reaping uses /proc and waitpid')
        return
    with tempfile.TemporaryDirectory(prefix='totk-spawn-reap-') as temp:
        folder = Path(temp)
        executable = platform_layer.build(args.cc, Path(__file__).with_suffix('.c'), folder, without=('thread',))
        data = folder / 'files'
        data.mkdir()
        subprocess.run([str(executable), str(data)], check=True, timeout=15)


if __name__ == '__main__':
    main()