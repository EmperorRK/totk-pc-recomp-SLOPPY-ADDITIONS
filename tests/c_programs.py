"""For tests that are C programs: builds a source in several ways at once and runs each result.

The programs go into a folder of their own below TEMP/totk-tests, the one a virus scanner can be told to leave alone.
"""
import argparse
import os
import subprocess
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
LIKE_THE_GAME = ['-fno-strict-aliasing', '-I', str(ROOT / 'runtime')]


def arguments(doc):
    """A parser with the one argument all of these tests have."""
    parser = argparse.ArgumentParser(description=doc.splitlines()[0])
    parser.add_argument('--cc', default=os.environ.get('CC') or 'clang', help='the clang to use (default: CC, or the one on PATH)')
    return parser


def build_and_run(cc, ways, sources, args=(), limit=300):
    """ways: {name: flags}; sources: files, or C text. Prints what each program says, and returns how many failed."""
    parent = Path(tempfile.gettempdir())
    parent = parent if parent.name == 'totk-tests' else parent / 'totk-tests'
    parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=parent, ignore_cleanup_errors=True) as work:
        files = []
        for n, source in enumerate(sources):
            if isinstance(source, str):
                file = Path(work) / f'made{n}.c'
                file.write_text(source, 'utf-8')
                source = file
            files.append(str(source))

        def one(item):
            n, (name, flags) = item
            exe = Path(work) / f'way{n}.exe'
            built = subprocess.run([cc, *LIKE_THE_GAME, *flags, *files, '-lm', '-o', str(exe)], capture_output=True, encoding='utf-8', errors='replace')
            if built.returncode:
                return False, f'{name}: does not compile\n{built.stderr}'
            try:
                ran = subprocess.run([str(exe), *map(str, args)], capture_output=True, encoding='utf-8', errors='replace', timeout=limit)
            except subprocess.TimeoutExpired:
                return False, f'{name}: not finished after {limit} s'
            return ran.returncode == 0, f'{name}: {ran.stdout.strip()}' + (f'\n(exit code {ran.returncode}) {ran.stderr}' if ran.returncode else '')

        with ThreadPoolExecutor(min(6, os.cpu_count() or 1)) as pool:
            results = list(pool.map(one, enumerate(ways.items())))
    for _, text in results:
        print(text)
    return sum(not passed for passed, _ in results)
