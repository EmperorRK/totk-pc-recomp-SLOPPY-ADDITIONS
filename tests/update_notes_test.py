"""Build and run tests/update_notes_test.c: runtime/update.c's What's new notes and the first start after an in-game
update, with the platform, the settings and the menu replaced by the test's fixtures.

    python tests/update_notes_test.py --out build/update-notes-test
"""
import argparse
import subprocess
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--cc', default='clang')
    parser.add_argument('--out', type=Path, required=True, help='a new folder under build/')
    args = parser.parse_args()
    source = Path(__file__).resolve().parents[1]
    out = args.out.resolve()
    if not out.is_relative_to(source / 'build'):
        parser.error('--out must be under build/')
    if out.exists():
        parser.error('--out must be a new directory')
    # the install folder update.c looks at: build-cache/update and a build kit with installer/selfupdate.py
    for rel in ('build-cache/update', 'build-kit/python', 'build-kit/installer'):
        (out / 'install' / rel).mkdir(parents=True)
    (out / 'install' / 'build-kit' / 'python' / 'python.exe').write_bytes(b'')
    for name in ('setup', 'setup-2'):   # staged updates
        (out / 'install' / 'build-cache' / 'update' / name / 'python').mkdir(parents=True)
        (out / 'install' / 'build-cache' / 'update' / name / 'python' / 'python.exe').write_bytes(b'')
    (out / 'install' / 'build-kit' / 'installer' / 'selfupdate.py').write_bytes(b'')
    exe = out / 'update_notes_test.exe'
    subprocess.run([args.cc, '-std=gnu17', '-Wall', '-Wextra', '-Werror', '-I', str(source / 'runtime'),
                    str(Path(__file__).with_suffix('.c')), str(source / 'runtime' / 'update.c'), '-o', str(exe)],
                   check=True)
    subprocess.run([str(exe), str(out / 'install')], check=True)


if __name__ == '__main__':
    main()
