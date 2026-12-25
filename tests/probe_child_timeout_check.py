"""Exercise production probe-child deadlines with real self-spawned synthetic children.

python tests/probe_child_timeout_check.py --cc clang
No game, graphical window, or external service is started.
"""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

import platform_layer


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cc', required=True)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='totk-probe-child-') as temp:
        folder = Path(temp)
        executable = platform_layer.build(args.cc, Path(__file__).with_suffix('.c'), folder)
        environment = os.environ.copy()
        environment.pop('FIXTURE_CHILD_MODE', None)
        subprocess.run([str(executable)], env=environment, check=True, timeout=15)


if __name__ == '__main__':
    main()