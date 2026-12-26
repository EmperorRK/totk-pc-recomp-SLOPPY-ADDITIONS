"""The unit tests of the renderer's memory, submissions, uniforms, shaders and pipelines: each compiles its files against a pretended driver.

Like tests/present_units_check.py, but these run real threads and touch real memory, through runtime/platform. No game, window or GPU.
--only <name> ... runs some.

python tests/render_units_check.py --cc <clang> --deps <folder with include/vulkan>
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / 'runtime'
WIN = os.name == 'nt'
LIBS = 'pthread winmm bcrypt ole32 uuid advapi32 shell32 user32 psapi' if WIN else 'pthread m dl'

# test: the files under test, the argument lists of its runs, more flags
UNITS = {
    'ahead':     ('vk_ahead vk_ahead_check', [[]], []),
    'bufdesc':   ('vk_bufdesc vk_ubupdate vk_uboverlay', [[], ['1'], ['2']], []),
    'bury':      ('vk_bury vk_upload', [[]], []),
    'done':      ('vk_done', [[]], []),
    'gputime':   ('vk_gputime', [[]], []),
    'landing':   ('vk_landing', [[]], []),
    'mirror':    ('vk_mirror vk_wback vk_landing', [[str(i)] for i in range(6)], []),
    'pagegen':   ('vk_pagegen', [[]], []),
    'poolmap':   ('vk_poolmap', [[]], []),
    'pools':     ('vk_pools vk_poolmem vk_poolmap', [[]], []),
    'room':      ('vk_room', [[]], ['-Dplat_now_ns=test_now_ns']),
    'headroom':  ('vk_headroom', [[], ['off']], ['-Dplat_now_ns=test_now_ns']),
    'shadow':    ('vk_shadow vk_shmerge vk_landing', [[]], []),
    'shmerge':   ('vk_shmerge', [[]], []),
    'sync':      ('vk_sync vk_done vk_gputime', [[]], []),
    'usnap':     ('vk_usnap vk_grains', [[]], []),
    'drawstate': ('vk_drawstate vk_streams', [[str(i)] for i in range(7)], []),
    'fixedfn':   ('vk_fixedfn vk_dynamic vk_formats', [[]], []),
    'layout':    ('vk_layout', [[]], []),
    'pipebuild': ('vk_pipebuild vk_fixedfn vk_varying', [[]], []),
    'pipes':     ('vk_pipes', [[]], []),
    'spirv':     ('vk_spirv', [[]], []),
    'varying':   ('vk_varying', [[]], []),
    'last_block': ('last_block', [[]], []),
    'object_motion': ('object_motion last_block', [[]], []),
    'support_block': ('support_block', [[]], []),
    'met':          ('', [[]], []),
    'store':        ('', [[]], []),
    'program':      ('gfx_store sha256', [[]], []),
    'reflect':      ('gfx_reflect', [[]], []),
    'translator':   ('gfx_reflect gfx_store', [[]], []),
    'gradients':    ('gfx_gradients', [[]], []),
    'shader':       ('gfx_shader gfx_gradients gfx_store gfx_program gfx_reflect', [[]], []),
    'shader_ahead': ('gfx_ahead', [[]], []),
    'pipecache':    ('vk_pipecache', [[]], []),
    'pipekeys':     ('', [[]], []),
    'warm':         ('', [[]], []),
    'allow':        ('vk_allow', [[]], []),
}


def run(cmd, folder, seconds=110):
    try:
        r = subprocess.run([str(c) for c in cmd], capture_output=True, text=True, timeout=seconds, cwd=folder)
    except subprocess.TimeoutExpired:
        return f'still running after {seconds} seconds'
    return '' if not r.returncode else f'exit {r.returncode}\n{(r.stdout + r.stderr)[-2500:]}'


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--cc', default='clang')
    ap.add_argument('--deps', type=Path, default=Path(os.environ.get('DEPS', ROOT / 'toolchain/deps-mingw')))
    ap.add_argument('--only', choices=UNITS, nargs='+')
    args = ap.parse_args()
    flags = ['-std=gnu11', '-O2', '-g', '-Wall', '-Wno-unused-function', '-fno-strict-aliasing', '-march=x86-64-v3', '-mno-red-zone', '-DRT_CPU_LEVEL=3', '-DRT_LIFTED_ABI=2',
             '-D_WIN32_WINNT=0x0A00' if WIN else '-D_GNU_SOURCE', f'-I{RUNTIME}', f'-I{ROOT}', f'-I{args.deps}/include', f'-I{args.deps}/include/vma']
    names = args.only or list(UNITS)
    failed = 0
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as tmp, ThreadPoolExecutor(4) as pool:
        tmp = Path(tmp)
        platform = sorted(p for p in (RUNTIME / 'platform').glob('plat_*.c') if not p.stem.endswith('_linux' if WIN else '_win'))
        objects = [tmp / f'{p.stem}.o' for p in platform]
        for said in pool.map(lambda po: run([args.cc, *flags, '-w', '-c', po[0], '-o', po[1]], tmp), zip(platform, objects)):
            if said:
                sys.exit(f'the platform layer does not compile: {said}')

        # As a library, so that a test can have a clock or a memory size of its own
        said = run([Path(args.cc).with_name('llvm-ar' + Path(args.cc).suffix) if Path(args.cc).parent.name else 'llvm-ar', 'rcs', tmp / 'plat.lib', *objects], tmp)
        if said:
            sys.exit(f'llvm-ar: {said}')

        def check(name):
            parts, runs, more = UNITS[name]
            exe = tmp / f'{name}{".exe" if WIN else ""}'
            said = run([args.cc, *flags, '-Werror', *more, ROOT / f'tests/{name}_test.c', *(RUNTIME / f'{p}.c' for p in parts.split()), tmp / 'plat.lib',
                        *(f'-l{x}' for x in LIBS.split()), '-o', exe], tmp)
            start = time.monotonic()
            with ThreadPoolExecutor(2) as two:       # a test's runs do not share anything
                said = said or next(filter(None, two.map(lambda one: run([exe, *one], tmp), runs)), '')
            return said, time.monotonic() - start

        for name, (said, took) in zip(names, pool.map(check, names)):
            failed += bool(said)
            print(f'{"FAIL" if said else "ok  "} {name}{": " + said if said else f" ({took:.0f} s)"}', flush=True)
    print(f'{len(names) - failed} of {len(names)} units passed')
    sys.exit(bool(failed))


if __name__ == '__main__':
    main()
