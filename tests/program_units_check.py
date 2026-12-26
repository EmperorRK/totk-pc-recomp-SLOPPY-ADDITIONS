"""The unit tests of the program's frame: the start, the command line, the log, the crash report, the self-test and what the translated
code calls. Each compiles its files against a pretended rest of the program; the self-test runs with the real memory, dispatcher and host calls.

No game and no totk.exe. --only <name> runs one.

python tests/program_units_check.py --cc <clang>
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / 'runtime'
WINDOWS = os.name == 'nt'
SYSTEM = 'win' if WINDOWS else 'linux'
PLATFORM = [p.relative_to(RUNTIME).as_posix() for p in sorted((RUNTIME / 'platform').glob('plat_*.c'))
            if p.stem.rsplit('_', 1)[1] in (SYSTEM, 'file', 'sync', 'thread')]
LIBS = ['-lole32', '-lshell32', '-luuid', '-lpsapi', '-lbcrypt', '-lwinmm', '-lws2_32'] if WINDOWS else ['-lpthread', '-ldl']

# test: the files with it, the argument lists of its runs, the libraries
UNITS = {
    'main':        ([], [[]], []),
    'cmdline':     (['cmdline.c'], [[]], []),
    'logfile':     (['logfile.c'], [[], ['timed'], ['none'], ['full'], ['stderr'], ['refuse']], []),
    'crash':       (['crash.c'], [[]], []),
    'guest_calls': (['guest_calls.c', 'sha256.c'], [[]], []),
    'selftest':    (['memory.c', 'mem_map.c', 'mem_pages.c', 'mem_kernel.c', 'dispatch.c', 'hostfn.c', *PLATFORM], [[]], LIBS),
}
if not WINDOWS:
    del UNITS['crash']          # its made up memory and threads are Windows'


def check(name, cc, folder):
    """One unit: (passed, what it printed)."""
    parts, runs, libs = UNITS[name]
    exe = folder / (name + '_test' + ('.exe' if WINDOWS else ''))
    build = subprocess.run([cc, '-std=gnu11', '-O1', '-g', '-Wall', '-Werror', '-Wno-unused-function', '-fno-strict-aliasing', '-march=x86-64-v3', '-D_WIN32_WINNT=0x0A00',
                            '-DRT_CPU_LEVEL=3', '-DRT_LIFTED_ABI=2', f'-I{RUNTIME}', f'-I{folder}', str(ROOT / f'tests/{name}_test.c'),
                            *(str(RUNTIME / p) for p in parts), *libs, '-lm', '-o', str(exe)], capture_output=True, text=True)
    if build.returncode:
        return False, build.stderr[-3000:]
    for run in runs:
        own = folder / '_'.join([name, *run])   # what a run writes
        own.mkdir()
        try:
            r = subprocess.run([str(exe), *run], capture_output=True, text=True, timeout=120, cwd=own)
        except subprocess.TimeoutExpired:
            return False, f'{" ".join(run)}: still running after two minutes'
        if r.returncode:
            return False, f'{" ".join(run)}: exit {r.returncode}\n{(r.stdout + r.stderr)[-2000:]}'
    return True, r.stdout.strip() or f'{len(runs)} runs'


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--cc', default='clang')
    ap.add_argument('--only', choices=UNITS)
    args = ap.parse_args()
    names = [args.only] if args.only else list(UNITS)
    failed = 0
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as tmp, ThreadPoolExecutor(4) as pool:
        tmp = Path(tmp)
        (tmp / 'layout.h').write_text('#define MOD_MAIN_BASE 0x7000000000ull\n')    # of the generated ones
        for name, (ok, said) in zip(names, pool.map(lambda n: check(n, args.cc, tmp), names)):
            failed += not ok
            print(f'{"ok  " if ok else "FAIL"} {name}: {said}')
    print(f'{len(names) - failed} of {len(names)} units passed')
    sys.exit(bool(failed))


if __name__ == '__main__':
    main()
