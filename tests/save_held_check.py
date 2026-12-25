"""Saves while another program holds a file, and the game ended at any point of a save or of the start after it.

    python tests/save_held_check.py --cc <clang> [--deps <folder with include/ and lib/>] [--source <another fs_host.c>]

The next start must load the newest save, whole. Made-up saves in a temporary folder only.
"""
import argparse
import os
import shutil
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def build(args, folder):
    source = args.source.read_text(encoding='utf-8')
    marker = '// ---- mounts and paths'
    if source.count(marker) != 1:
        raise SystemExit('the save part of fs_host.c ends somewhere else now')
    (folder / 'save_startup.c').write_text(source[:source.index(marker)], encoding='utf-8')
    exe = folder / ('check.exe' if os.name == 'nt' else 'check')
    command = [args.cc, '-w', '-O1', '-flto', '-march=x86-64-v3', '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
               f'-I{ROOT / "runtime"}', f'-I{ROOT / "runtime/platform"}', f'-I{folder}']
    if args.deps:
        command += [f'-I{args.deps / "include"}', f'-L{args.deps / "lib"}']
    if os.name == 'nt':
        command += ['-D_WIN32_WINNT=0x0A00', '-Wl,--exclude-all-symbols']
    command += [str(ROOT / 'tests/save_held_check.c'), str(ROOT / 'runtime/sha256.c'), '-o', str(exe)]
    command += ['-lbcrypt', '-lpsapi', '-luser32', '-lwinmm', '-lole32', '-lshell32', '-luuid'] if os.name == 'nt' else \
               ['-lpthread', '-ldl', '-lm']
    subprocess.run(command, check=True)
    return exe


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--cc', required=True)
    parser.add_argument('--deps', type=Path)
    parser.add_argument('--source', type=Path, default=ROOT / 'runtime/fs_host.c')
    args = parser.parse_args()
    bad = []
    with tempfile.TemporaryDirectory(prefix='totk-save-held-', ignore_cleanup_errors=True) as temp:
        temp = Path(temp)
        exe = build(args, temp)

        def run(profile, *more):
            r = subprocess.run([str(exe), str(profile), *map(str, more)], capture_output=True, text=True, timeout=60)
            return r.returncode, r.stdout

        def loaded(out):
            return next((line[7:] for line in out.splitlines() if line.startswith('loaded ')), out[-300:])

        def case(job):
            how, at_save, at_start = job
            profile = temp / f'{how}-{at_save}-{at_start}'
            first, said = run(profile, how, at_save)
            if at_start:
                run(profile, 'load', at_start)
            _, out = run(profile, 'load')
            again = loaded(run(profile, 'load')[1])
            got = loaded(out)
            # ended before the commit point, save 4 may be lost, but never half of it; and it stays what it was
            good = got in (('4 4 1',) if first == 0 else ('3 3 1', '4 4 1')) and again == got
            shutil.rmtree(profile, ignore_errors=True)
            return job, good, got, first, said

        plain = [case((how, 0, 0)) for how in ('none', 'save', 'commit')]
        jobs = []
        for (how, _, _), good, got, _, said in plain:
            print(f'{how}: the next start loads {got}: {"ok" if good else "WRONG"}')
            if not good:
                bad.append(how)
            steps = int(said.split('changes ')[-1])
            jobs += [(how, k, 0) for k in range(1, steps + 1)] + [(how, 0, k) for k in range(1, 40, 2)]
            jobs += [(how, k, n) for k in range(1, steps + 1, 5) for n in (3, 8, 13)]
        with ThreadPoolExecutor(8) as pool:
            results = list(pool.map(case, jobs))
    ended = sum(r[3] == 5 for r in results)
    wrong = [r for r in results if not r[1]]
    print(f'{len(results)} runs ended early, {ended} of them in the save: {len(wrong)} load a wrong save')
    for job, _, got, *_ in wrong[:10]:
        print('  WRONG', job, got)
    if bad or wrong:
        sys.exit(1)


if __name__ == '__main__':
    main()
