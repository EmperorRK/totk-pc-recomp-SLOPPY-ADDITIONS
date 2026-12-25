"""Stress tests of the platform layer (runtime/platform) and proof that they notice faults.

    python tests/platform_test.py --cc clang [--secs 0.5] [--only sync,thread] [--no-faults] [--cflags "..."]

Builds each tests/platform_<name>_test.c with the layer's sources of this system and runs it. Then every planted fault
(tests/platform_faults.py) goes into a private copy of the sources, one at a time, and the test has to fail or hang on
it; a fault nobody notices fails this check. Exit 1 when anything is wrong.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tempfile

import platform_faults
import platform_layer

ROOT = Path(__file__).resolve().parents[1]
LAYER = ROOT / 'runtime/platform'
WIN = os.name == 'nt'


def compiler(args, layer, out):
    return [args.cc, *shlex.split(args.cflags), '-Wall', *platform_layer.flags(out, layer)]


def call(cmd, what):
    r = subprocess.run(cmd, capture_output=True, text=True, errors='replace')
    if r.returncode:
        raise SystemExit(f'cannot build {what}:\n{r.stderr[-3000:]}')


def compile_all(args, layer, files, out):
    """{source stem: object} of files, compiled against the headers in layer."""
    command = compiler(args, layer, out)
    objects = {p.stem: out / (p.stem + '.o') for p in files}
    with ThreadPoolExecutor(min(args.jobs, 6)) as pool:
        list(pool.map(lambda p: call([*command, '-c', str(p), '-o', str(objects[p.stem])], p.name), files))
    return objects


def link(args, name, objects, out):
    exe = out / (name + ('.exe' if WIN else ''))
    call([args.cc, *shlex.split(args.cflags), *map(str, objects.values()), '-o', str(exe), *platform_layer.LIBS], name)
    return exe


def test_source(name):
    return ROOT / f'tests/platform_{name}_test.c'


def run(exe, secs, only=None, limit=120):
    """(what happened, output): ok, failed, or hung."""
    try:
        r = subprocess.run([str(exe), str(secs), *([only] if only else [])], capture_output=True, text=True, errors='replace',
                           timeout=limit, cwd=exe.parent)
    except subprocess.TimeoutExpired as e:
        return 'hung', str(e.stdout or '')
    return ('ok' if r.returncode == 0 else 'hung' if r.returncode == 3 else f'failed ({r.returncode})'), r.stdout + r.stderr


def planted(args, top, objects, i, name, fault):
    what, file, old, new, part = fault
    folder = top / f'fault{i}'
    shutil.copytree(LAYER, folder / 'platform')
    path = folder / 'platform' / file
    text = path.read_text(encoding='utf-8')
    if text.count(old) != 1:
        return False, f'{name}: fault "{what}" fits {text.count(old)} places in {file}, not 1'
    path.write_text(text.replace(old, new), encoding='utf-8')
    # only what the fault touches is compiled again
    files = [path] if path.suffix == '.c' else [*platform_layer.sources(folder / 'platform'), test_source(name)]
    changed = compile_all(args, folder / 'platform', files, folder)
    own = {k: v for k, v in objects.items() if not k.endswith('_test') or k == test_source(name).stem}
    exe = link(args, name, {**own, **changed}, folder)
    for _ in range(3):   # a rare interleaving gets three chances
        got, out = run(exe, args.secs, part, 40)
        if got != 'ok':
            line = next((l for l in out.splitlines() if l.startswith(('FAIL', 'HANG'))), got)
            shutil.rmtree(folder, ignore_errors=True)
            return True, f'{name}: "{what}" noticed: {line[:110]}'
    return False, f'{name}: "{what}" in {file} was NOT noticed'


def no_core_dumps():
    """Planted faults crash on purpose. A dump handler behind a pipe (WSL has one) ignores a limit of 0; at a limit of 1
    byte Linux writes no dump at all, to a file or to a pipe."""
    if not WIN:
        import resource
        hard = resource.getrlimit(resource.RLIMIT_CORE)[1]
        resource.setrlimit(resource.RLIMIT_CORE, (min(1, hard) if hard >= 0 else 1, hard))


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--cc', default=os.environ.get('CC', 'clang'))
    ap.add_argument('--cflags', default='', help='more compiler arguments (a sysroot)')
    ap.add_argument('--secs', type=float, default=0.5, help='length of each stress part')
    ap.add_argument('--only', default='')
    ap.add_argument('--no-faults', action='store_true')
    ap.add_argument('--jobs', type=int, default=6)
    args = ap.parse_args()
    no_core_dumps()
    names = [n for n in platform_faults.FAULTS if not args.only or n in args.only.split(',')]
    bad = 0
    # One folder for the programs of all tests, which a virus scanner can be told to leave alone
    parent = Path(tempfile.gettempdir()) / 'totk-tests'
    parent.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='totk-platform-', dir=parent, ignore_cleanup_errors=True) as tmp:
        top = Path(tmp)
        out = top / 'base'
        objects = compile_all(args, LAYER, [*platform_layer.sources(LAYER), out / 'stub.c', *map(test_source, names)], out)
        for name in names:   # one at a time: they load every processor
            exe = link(args, name, {k: v for k, v in objects.items() if not k.endswith('_test') or k == test_source(name).stem}, out)
            got, said = run(exe, args.secs)
            print(f'{name}: {got}', flush=True)
            if got != 'ok':
                print(said)
                bad += 1
        if not args.no_faults:
            system = 'win' if WIN else 'linux'
            todo = [(n, f) for n in names for f in platform_faults.spelled(platform_faults.FAULTS[n], system)]
            with ThreadPoolExecutor(args.jobs) as pool:
                for ok, line in pool.map(lambda x: planted(args, top, objects, x[0], *x[1]), enumerate(todo)):
                    print(('ok    ' if ok else 'FAIL  ') + line, flush=True)
                    bad += not ok
            print(f'{len(todo)} planted faults')
    print('platform test: ' + (f'{bad} problems' if bad else 'all passed'))
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
