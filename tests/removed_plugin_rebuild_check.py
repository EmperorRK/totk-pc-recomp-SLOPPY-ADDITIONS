"""Check the actual manual-rebuild predicate with controlled mod/plugin states and synthetic files.

python tests/removed_plugin_rebuild_check.py --cc clang [--source /path/to/baseline]
No game files, plugin binaries, rebuild processes or external services are used.
"""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cc', required=True)
    parser.add_argument('--source', type=Path, default=ROOT, help='repository source to test (default: this checkout)')
    args = parser.parse_args()
    root = args.source.resolve()
    with tempfile.TemporaryDirectory(prefix='totk-removed-plugin-') as temp:
        folder = Path(temp)
        executable = folder / ('check.exe' if os.name == 'nt' else 'check')
        command = [args.cc, '-O2', '-march=x86-64-v3', '-I', str(root / 'runtime'),
                   str(Path(__file__).with_suffix('.c')), str(root / 'runtime/mods_rebuild.c'), '-o', str(executable)]
        subprocess.run(command, check=True, timeout=120)
        data = folder / 'data'
        (data / 'build-cache').mkdir(parents=True)
        result = subprocess.run([str(executable), str(data)], timeout=30)
        raise SystemExit(result.returncode)


if __name__ == '__main__':
    main()
