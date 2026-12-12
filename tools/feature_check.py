"""Check a feature checkout before packaging. No compiler, installer or game is started.

The runtime comparison uses the checkout's current cache rules on both sides.
Tests always use the files on disk, even when comparing two revisions.
"""
import argparse
import os
from pathlib import Path, PurePosixPath
import subprocess
import sys
import time


def matches(rel, patterns):
    path = PurePosixPath(rel)
    return any(path.is_relative_to(p[:-3]) if p.endswith('/**') else len(path.parts) == 1 and path.match(p)
               for p in patterns)


def impact(root, base, head, abi):
    def git(*args):
        return subprocess.check_output(['git', *args], cwd=root)

    def commit(rev):
        return git('rev-parse', '--verify', '--end-of-options', rev + '^{commit}').decode().strip()

    start = commit(base)
    end = commit(head) if head else None
    names = git('diff', '--name-only', '--no-renames', '-z', start, *([end] if end else []), '--', 'runtime/')
    if not end:
        names += git('ls-files', '-z', '--others', '--exclude-standard', '--', 'runtime/')
    paths = sorted(set(names.decode().split('\0')) - {''})
    old = set(git('ls-tree', '-r', '-z', '--name-only', start, '--', 'runtime/').decode().split('\0'))
    new = set(git('ls-tree', '-r', '-z', '--name-only', end, '--', 'runtime/').decode().split('\0')) if end else None
    changes = {kind: [] for kind in abi.ABI_SPECS}
    for path in paths:
        rel = path.removeprefix('runtime/')
        kinds = [kind for kind, (_, _, patterns) in abi.ABI_SPECS.items() if matches(rel, patterns)]
        if not kinds:
            continue
        before = git('show', start + ':' + path) if path in old else None
        if end:
            after = git('show', end + ':' + path) if path in new else None
        else:
            after = (root / path).read_bytes() if (root / path).is_file() else None

        def source(kind, data):
            if data is None:
                return None
            if hasattr(abi, 'abi_source'):
                return abi.abi_source(kind, rel, data)
            return data.replace(b'\r\n', b'\n')

        for kind in kinds:
            if source(kind, before) != source(kind, after):
                changes[kind].append(path)
    print(f'Runtime inputs changed from {base} to {head or "working tree"} under checkout rules')
    for kind, files in changes.items():
        print(f'  {kind:7}  {", ".join(files) or "none"}')
    print('The installer also checks the generator, game, mods, tools and cache state.', flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--checkout', type=Path, default=Path(__file__).resolve().parents[1])
    parser.add_argument('--base', default='HEAD', help='compare runtime sources against this revision')
    parser.add_argument('--head', help='end revision for the source comparison only')
    parser.add_argument('--py314', type=Path, help='installer Python including its dependencies')
    args = parser.parse_args()
    root = args.checkout.resolve()
    py = (args.py314 or root / '.venv-py314/Scripts/python.exe').absolute()
    if not (root / 'tools/runtime_abi.py').is_file():
        parser.error(f'no tools/runtime_abi.py in {root}')
    if not py.is_file():
        parser.error('provide --py314 with a local installer Python')
    sys.dont_write_bytecode = True
    sys.path.insert(0, str(root / 'tools'))
    import runtime_abi

    start = time.perf_counter()
    print(f'Checking {root}', flush=True)
    try:
        impact(root, args.base, args.head, runtime_abi)
    except (OSError, subprocess.CalledProcessError) as error:
        parser.error(f'cannot compare runtime sources ({error})')
    # An embedded setup Python can have its own kit on sys.path. Prefer this checkout.
    bootstrap = ("import sys, pathlib, runpy; root = pathlib.Path.cwd(); "
                 "sys.path[:0] = [str(root), str(root / 'tools')]; sys.argv = sys.argv[1:]; "
                 "runpy.run_path(sys.argv[0], run_name='__main__')")
    commands = [
        ('Settings coverage', sys.executable, 'tests/settings_doc_check.py'),
        ('Menu pages', sys.executable, 'tools/menu_map.py', '--check'),
        ('Shader header freshness', py, 'tools/build_shaders.py', '--check'),
        ('Installer cache keys', py, 'tests/installer_test.py', 'RuntimeAbiTest', 'LiftKeyTest',
         'PrepareKeysTest', 'PluginsStaleTest', 'CompileKeyTest'),
    ]
    env = dict(os.environ, PYTHONDONTWRITEBYTECODE='1')
    failed = []
    for name, python, *command in commands:
        t = time.perf_counter()
        p = subprocess.run([python, '-B', '-c', bootstrap, *command], cwd=root, env=env,
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors='replace')
        print(f'{"FAIL" if p.returncode else "PASS"}  {time.perf_counter()-t:.2f} s  {name}', flush=True)
        if p.stdout.strip():
            print(p.stdout.strip())
        if p.returncode:
            failed.append(name)
    print(f'{len(failed)} failed in {time.perf_counter()-start:.2f} s')
    return int(bool(failed))


if __name__ == '__main__':
    sys.exit(main())
