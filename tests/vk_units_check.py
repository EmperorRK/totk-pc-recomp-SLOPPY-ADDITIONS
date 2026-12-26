"""The unit tests of the window back ends and the small renderer files: each compiles its files against a pretended system.

No game, window or GPU. --only <name> runs one; --seeds N runs the random parts with that many seeds.

python tests/vk_units_check.py --cc <clang> --deps <folder with include/vulkan and include/SDL3>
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

# test: the files under test it does not include itself, the argument lists of its runs, whether it also takes `random <seed>`, the system it needs
UNITS = {
    'window_win': (['window_ask'], [[]], True, 'nt'),
    'window_sdl': (['window_ask'], [[], ['no_video'], ['no_vulkan']], True, None),
    'null':       (['gfx_null', 'gfx_backend', 'vk_formats'], [[], ['null'], ['outside']], True, None),
    'crumbs':     (['vk_crumbs'], [[]], True, None),
    'device':     (['vk_device'], [[]], True, None),
    'fault':      ([], [[str(n)] for n in range(10)], True, None),
    'caps':       (['vk_caps'], [[]], True, None),
    'deswizzle':  (['vk_deswizzle', 'vk_own'], [[]], True, None),
    'mvprev':     ([], [[], ['check'], ['hash'], ['off']], True, None),
    'shader_probe': (['probe_census'], [[str(n)] for n in range(19)], False, None),
    'window_probe': (['vk_own', 'vk_own_image'], [[str(n)] for n in range(37)], False, None),
    'fsr':        (['vk_fsr', 'vk_own', 'vk_own_image'], [[]], True, None),
    'contact':    (['vk_contact', 'vk_own', 'vk_own_image'], [[]], True, None),
    'ffx':        ([], [[], ['no_dll'], *(['no_entry', str(n)] for n in range(1, 5))], True, 'nt'),
    'hdr':        (['vk_hdr', 'vk_hdr_shader', 'vk_hdr_pass', 'vk_hdr_srgb', 'vk_own', 'vk_own_image'], [[]], True, None),
    'astc':       (['vk_astc', 'vk_astc_plan', 'vk_astc_time', 'astc_tables', 'tex_astc', 'vk_own'], [[]], True, None),
}


def check(name, args, folder):
    """One unit: (passed, what it printed)."""
    parts, runs, seeded, system = UNITS[name]
    if system and system != os.name:
        return True, 'not on this system'
    exe = folder / (name + ('.exe' if os.name == 'nt' else ''))
    build = subprocess.run(
        [args.cc, '-std=gnu11', '-O1', '-g', '-Wall', '-Werror', '-Wno-unused-function', '-fno-strict-aliasing', '-march=x86-64-v3',
         '-D_WIN32_WINNT=0x0A00', '-DRT_CPU_LEVEL=3', '-DRT_LIFTED_ABI=2', f'-I{RUNTIME}', f'-I{args.deps}/include', f'-I{args.deps}/include/vma',
         str(ROOT / f'tests/{name}_test.c'), *(str(RUNTIME / f'{p}.c') for p in parts), '-lm', '-o', str(exe)],
        capture_output=True, text=True)
    if build.returncode:
        return False, build.stderr[-3000:]
    said = []
    for run in runs + [['random', str(s + 1)] for s in range(args.seeds if seeded else 0)]:
        try:
            r = subprocess.run([str(exe), *run], capture_output=True, text=True, timeout=60, cwd=folder)
        except subprocess.TimeoutExpired:
            return False, f'{" ".join(run)}: still running after a minute'
        if r.returncode:
            return False, f'{" ".join(run) or "the cases"}: exit {r.returncode}\n{(r.stdout + r.stderr)[-2000:]}'
        said.append(' '.join(run) or 'cases')
    return True, ', '.join(said)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--cc', default='clang')
    ap.add_argument('--deps', type=Path, default=Path(os.environ.get('DEPS', ROOT / 'toolchain/deps-mingw')))
    ap.add_argument('--only', choices=UNITS)
    ap.add_argument('--seeds', type=int, default=5)
    args = ap.parse_args()
    names = [args.only] if args.only else list(UNITS)
    failed = 0
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as tmp, ThreadPoolExecutor(4) as pool:
        for name, (ok, said) in zip(names, pool.map(lambda n: check(n, args, Path(tmp)), names)):
            failed += not ok
            print(f'{"ok  " if ok else "FAIL"} {name}: {said}')
    print(f'{len(names) - failed} of {len(names)} units passed')
    sys.exit(bool(failed))


if __name__ == '__main__':
    main()
