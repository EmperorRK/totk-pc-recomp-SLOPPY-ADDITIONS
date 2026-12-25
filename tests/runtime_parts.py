"""Runs whole files of runtime/ in a small program of a test, without the rest of the runtime.

    exe = build(folder, 'frame', ['frame_rate.c', 'patches.c'], TEST_C, headers={'layout.h': '...'})

The files are compiled as they are, not cut into pieces, so a test does not depend on how they are written. TEST_C has
main and those functions of the rest that the test wants to answer. Every other name the linker misses becomes a function
that reports itself and ends the program with exit code 97.
"""
import os
import re
import subprocess
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from diff.common import ROOT, compiler, compiler_env

FLAGS = ['-std=gnu11', '-O1', '-g0', '-UNDEBUG', '-Wno-everything', '-fno-strict-aliasing']
MISSING = '''#include <stdio.h>
#include <stdlib.h>
static void missing(const char *name) { fprintf(stderr, "the test reached %s, which it does not answer\\n", name); exit(97); }
'''


def build(folder, name, sources, test, headers={}, flags=()):
    """The program. sources: files in runtime/; headers: {name: text} of generated ones; flags: more of the compiler's."""
    folder = Path(folder)
    include, env = folder / f'{name}-include', {**compiler_env(), 'TMP': str(folder), 'TEMP': str(folder)}
    include.mkdir()
    for header, text in headers.items():
        (include / header).write_text(text, encoding='utf-8')

    def clang(*args):
        return subprocess.run([compiler(), *map(str, args)], capture_output=True, text=True, errors='replace', env=env)

    def compile(source):
        out = folder / f'{name}-{Path(source).stem}.o'
        done = clang('-c', source, '-o', out, *FLAGS, '-I', include, '-I', ROOT / 'runtime', *flags)
        if done.returncode:
            raise SystemExit(f'{source} does not compile:\n{done.stderr[:4000]}')
        return out

    main = folder / f'{name}-main.c'
    main.write_text(test, encoding='utf-8')
    with ThreadPoolExecutor() as pool:
        objects = list(pool.map(compile, [main, *(ROOT / 'runtime' / s for s in sources)]))
    exe = folder / (name + ('.exe' if os.name == 'nt' else ''))
    link = '-fuse-ld=lld', '-Wl,--error-limit=0', '-o', exe
    libraries = () if os.name == 'nt' else ('-lm', '-lpthread')
    done = clang(*objects, *link, *libraries)
    unknown = sorted(set(re.findall(r'undefined symbol: (\w+)', done.stderr)))
    if done.returncode and unknown:
        stubs = folder / f'{name}-missing.c'
        stubs.write_text(MISSING + ''.join(f'void {s}(void) {{ missing("{s}"); }}\n' for s in unknown), encoding='utf-8')
        done = clang(*objects, compile(stubs), *link, *libraries)
    if done.returncode:
        raise SystemExit(f'{name} does not link:\n{done.stderr[:4000]}')
    return exe
