"""Builds and runs the tests of the texture layer's modules (runtime/vk_sampler.c, vk_tex*.c) of the replay's
counters (vk_samples.c, vk_report.c), of the recorder thread (vk_rec.c, vk_callq.c) of the back end (vk_backend.c,
vk_presenter.c, vk_replayq.c, vk_shown.c) and of the replay itself (vk_exec.c, vk_chunks.c, vk_passes.c, vk_target.c,
vk_standin.c, vk_drawn.c), all at the same time.

    python tests/texture_tests.py --cc <clang> --deps <folder with include/vulkan and include/vma> [names]

Each compiles its module against a model of what lies around it, so neither a game nor a GPU is needed.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import subprocess
import tempfile

import platform_layer

ROOT = Path(__file__).resolve().parents[1]
# name: (modules, the arguments of each run)
TESTS = {
    'sampler': (['vk_sampler.c'], [[]]),
    'teximage': (['vk_teximage.c', 'nvn_tex.c'], [[]]),
    'texcopy': (['vk_texcopy.c', 'nvn_tex.c', 'tex_deswizzle.c'], [[]]),
    'untile':  (['nvn_tex.c', 'tex_deswizzle.c'], [[]]),
    'astc_mt': (['tex_astc_mt.c'], [[]]),
    'texmove': (['vk_texmove.c', 'vk_texfirst.c', 'vk_texcopy.c', 'nvn_tex.c', 'tex_deswizzle.c'], [[]]),
    'texage': (['vk_texage.c'], [[]]),
    'texslot': ([], [[]]),
    'texback': (['vk_texback.c'], [['192'], ['128']]),   # the side of the grass map: over and at the game's own
    'samples': (['vk_samples.c'], [[]]),
    'report': (['vk_report.c'], [[]]),
    'callq': (['vk_callq.c'], [[]]),
    'rec': (['vk_rec.c', 'vk_callq.c'], [['0'], ['1'], ['2']]),   # without the recorder thread, with it, and in turns
    'shown': (['vk_shown.c'], [[]]),
    'replayq': (['vk_replayq.c'], [[]]),
    # without and with the replay thread, and showing pictures only once they are drawn
    'backend': (['vk_backend.c', 'vk_presenter.c', 'vk_replayq.c', 'vk_shown.c'], [['0', '0'], ['1', '0'], ['0', '1'], ['1', '1']]),
    'standin': (['vk_standin.c', 'vk_drawn.c'], [[]]),
    'views':   (['vk_views.c'], [[]]),
    'bind':    (['vk_bind.c'], [[]]),
    'binds':   (['vk_binds.c'], [[]]),
    'uboverlay': (['vk_uboverlay.c'], [[]]),
    # as each ships, and with its switches and own checks
    'texdesc': (['vk_texdesc.c'], [['0'], ['1'], ['2'], ['3']]),
    'passreads': (['vk_passreads.c'], [['1'], ['0'], ['2']]),
    'twin':    (['vk_twin.c'], [['1'], ['0'], ['2']]),
    'shader_sel': (['vk_shader_sel.c'], [[]]),
    # in one stream, in chunks on the thread that submits, and in chunks on three and four threads
    'exec': (['vk_exec.c', 'vk_chunks.c', 'vk_passes.c', 'vk_target.c', 'vk_standin.c', 'vk_drawn.c', 'nvn_tex.c', 'vk_formats.c'],
             [['0', '1200'], ['1', '1200'], ['3', '1200'], ['4', '1200']]),
}


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--cc', default='clang')
    ap.add_argument('--deps', required=True)
    ap.add_argument('names', nargs='*', help=f'of {", ".join(TESTS)}; all without')
    args = ap.parse_args()
    names = args.names or list(TESTS)
    env = dict(os.environ, PATH=str(Path(args.cc).parent) + os.pathsep + os.environ['PATH'])
    with tempfile.TemporaryDirectory(prefix='texture-tests-') as d, ThreadPoolExecutor(min(6, os.cpu_count() or 1)) as pool:
        out = Path(d)
        flags = [*platform_layer.flags(out), '-Wall', '-Wno-unused-function', '-fno-strict-aliasing', '-DRT_CPU_LEVEL=3', '-I',
                 f'{args.deps}/include', '-I', f'{args.deps}/include/vma']

        def compile_one(src):
            obj = out / (src.stem + '.o')
            r = subprocess.run([args.cc, *flags, '-c', str(src), '-o', str(obj)], capture_output=True, text=True, errors='replace', env=env)
            return obj, r.stderr if r.returncode else ''

        layer = [*platform_layer.sources(), out / 'stub.c']
        files = {*layer, *(ROOT / 'tests' / f'{n}_test.c' for n in names), *(ROOT / 'runtime' / m for n in names for m in TESTS[n][0])}
        built = dict(zip(files, pool.map(compile_one, files)))
        bad = [e for _, e in built.values() if e]
        if bad:
            raise SystemExit('\n'.join(bad)[-4000:])

        def link(n):
            exe = out / f'{n}.exe'
            src = [ROOT / 'tests' / f'{n}_test.c', *(ROOT / 'runtime' / m for m in TESTS[n][0]), *layer]
            r = subprocess.run([args.cc, *(str(built[s][0]) for s in src), '-o', str(exe), *platform_layer.LIBS],
                               capture_output=True, text=True, errors='replace', env=env)
            return exe, r.stderr if r.returncode else ''

        exes = dict(zip(names, pool.map(link, names)))

        def run(job):
            name, argv = job
            exe, error = exes[name]
            if error:
                return name, False, error[-2000:]
            try:
                r = subprocess.run([str(exe), *argv], capture_output=True, text=True, errors='replace', timeout=100, env=env)
            except subprocess.TimeoutExpired:
                return name, False, 'took over 100 s'
            return name, r.returncode == 0, (r.stdout + r.stderr).strip()[-600:]

        failed = 0
        for name, ok, text in pool.map(run, [(n, a) for n in names for a in TESTS[n][1]]):
            print(f'{name}: {"ok" if ok else "FAILED"}: {text}')
            failed += not ok
    raise SystemExit(1 if failed else 0)


if __name__ == '__main__':
    main()
