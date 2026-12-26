"""The unit tests of the present path, the upscaler and the frame dump: each compiles its files against a pretended driver and clock.

No game, window or GPU. The modules: texel_image, vk_dump, vsync, frame_ring with present_pixels, low_latency, swapchain, ngx,
scene_follow, cam_jitter and game_fxaa for both game versions, upscaler, scene_motion, mv_measure, vk_mvcheck, vk_dlaa, frame generation with FSR 3.1, and gfx_present with its copies. --only <name> runs one; --seeds N runs the random parts with that many seeds.

python tests/present_units_check.py --cc <clang> --deps <folder with include/vulkan>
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

# test, or test:game version, which it is compiled for: the files under test, the argument lists of its runs, whether it also takes `random <seed>`
UNITS = {
    'texel_image': (['texel_image'], [[]], False),
    'dump':        (['vk_dump', 'texel_image'], [[]], False),
    'vsync':       (['vsync'], [[], ['wait']], False),
    'frame_ring':  (['frame_ring', 'present_pixels'], [[], ['buffer'], ['mapping'], ['image']], False),
    'low_latency': (['low_latency'], [['nv'], ['amd'], ['none']], False),
    'swapchain':   (['swapchain'], [[]], True),
    'ngx':         (['ngx'], [[]] + [[w] for w in ('path', 'open', 'init', 'extensions', 'params', 'order', 'capabilities', 'dlss', 'driver',
                                             'folder', 'NVSDK_NGX_VULKAN_CreateFeature', 'NVSDK_NGX_VULKAN_DestroyParameters')], False),
    'scene_follow': (['scene_follow'], [[]], False),
    'cam_jitter:121': (['cam_jitter'], [[]], False),
    'cam_jitter:143': (['cam_jitter'], [[]], False),
    'upscaler':    (['upscaler'], [[], ['dlss'], ['fsr3'], ['fsr4'], ['taa'], ['nonsense'], ['fsr3', 'camera alone']], False),
    'scene_motion': (['scene_motion'], [[], ['off']], False),
    'mv_measure':  (['mv_measure'], [[]], False),
    'mvcheck':     (['vk_mvcheck', 'mv_measure', 'texel_image'], [[], ['off'], ['often'], ['memory']], False),
    'game_fxaa:121': (['game_fxaa'], [[], ['refuse'], ['unknown'], ['small'], ['first']], False),
    'game_fxaa:143': (['game_fxaa'], [[], ['refuse'], ['unknown'], ['small'], ['first']], False),
    'dlaa':        (['vk_dlaa'], [[], ['engine'], ['memory'], ['debug']], False),
    'fg_camera':   (['fg_camera'], [[]], False),
    'fg_times':    (['fg_times'], [[], ['off'], ['pool']], False),
    'fg_pictures': (['fg_pictures', 'texel_image'], [[], ['halves'], ['shot', '5'], ['shot', 'w5'], ['noshot']] +
                    [['fault', w] for w in ('0', '1', '3', 'pipe', 'x', 'view')], False),
    'frame_gen':   (['vk_fg.cpp', 'vk_fsr3.cpp', 'ffx_host.cpp'],
                    [[], ['setting'], ['hdr'], ['test', '1'], ['test', '2'], ['debug'], ['behind'], ['behind', 'stuck'], ['upscaler'], ['lookups'], ['lookups', '1'], ['lookups', '2']] +
                    [['breaks', w] for w in ('backend', 'owner', 'image', 'flow', 'frames', 'prepare', 'picture', 'dispatch-flow', 'make')] +
                    [['upscaler', w] for w in ('behind', 'backend', 'owner', 'image', 'upscaler', 'upscale')], False),
    'present':     (['gfx_present', 'host_copy', 'frame_ring', 'present_pixels'], [[]], True),
}


def check(name, args, folder):
    """One unit: (passed, what it printed)."""
    parts, runs, seeded = UNITS[name]
    name, _, game = name.partition(':')
    exe = folder / (name + game + ('.exe' if os.name == 'nt' else ''))
    cpp = any(p.endswith('.cpp') for p in parts)     # AMD's headers are full of what -Wall finds
    ffx = RUNTIME / 'third_party/FidelityFX'
    more = [f'-I{ffx}/sdk/include', f'-I{ffx}/sdk/src/backends/shared', f'-I{ffx}/spirv'] if cpp else ['-std=gnu11']
    quiet = ['-Wno-unknown-pragmas', '-Wno-missing-braces'] if cpp else []
    build = subprocess.run(
        [args.cc, *more, '-O1', '-g', '-Wall', '-Werror', '-Wno-unused-function', *quiet, '-fno-strict-aliasing', '-march=x86-64-v3',
         '-D_WIN32_WINNT=0x0A00', '-DRT_CPU_LEVEL=3', '-DRT_LIFTED_ABI=2', f'-I{RUNTIME}', f'-I{args.deps}/include', f'-I{args.deps}/include/vma', *([f'-DGAME={game}'] if game else []),
         str(ROOT / f'tests/{name}_test.{"cpp" if cpp else "c"}'), *(str(RUNTIME / (p if '.' in p else f'{p}.c')) for p in parts), '-lm', '-o', str(exe)],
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
