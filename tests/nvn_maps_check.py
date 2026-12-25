"""Build and run tests/nvn_maps_check.c, then once more per planted fault, which it has to find.

python tests/nvn_maps_check.py [--clang <clang>]
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
FAULTS = [   # file, text, what stands there instead
    ('nvn_hmap.h', 'if (probed < ((s - gap) & mask)) continue;', ''),
    ('nvn_hmap.h', 'if (probed < ((s - gap) & mask))', 'if (1)'),
    ('nvn_hmap.h', 'big.vals[s] = m->vals[i];', 'big.vals[s] = m->vals[0];'),
    ('nvn_hmap.h', 'memcpy(&w, p + left - 8, 8);', 'memcpy(&w, p, 4);'),
    ('nvn_hmap.h', 'return h ^ h >> 32;', 'return h;'),
    ('nvn_hmap.h', 'm->n++;', 'm->n += m->n < 99;'),
    ('nvn_pool_index.h', 'from[half - 1].lo <= addr', 'from[half - 1].lo < addr'),
    ('nvn_pool_index.h', 'x->maxhi[i] = far = x->e[i].hi > far ? x->e[i].hi : far', 'x->maxhi[i] = far = x->e[i].hi'),
    ('nvn_pool_index.h', 'if (x->e[i].hi >= end) return', 'if (x->e[i].hi > end) return'),
    ('nvn_pool_index.h', 'if (__builtin_add_overflow(addr, (uintptr_t)len, &end)) return NULL;', 'end = addr + (uintptr_t)len;'),
    ('nvn_pool_index.h', '(size_t)(--x->n - at));\n    pidx_reach(x, at);', '(size_t)(--x->n - at));'),
]


def run(clang, fault):
    with tempfile.TemporaryDirectory() as d:
        d = Path(d)
        if fault:                                # the changed copy stands before the real one in the search order
            name, old, new = fault
            text = (ROOT / 'runtime' / name).read_text(encoding='utf-8')
            if text.count(old) != 1:
                raise SystemExit(f'{name}: the text of a planted fault is not there once: {old}')
            (d / name).write_text(text.replace(old, new), encoding='utf-8')
        exe = d / 'check.exe'
        subprocess.run([clang, '-std=gnu17', '-O1', '-g', '-w' if fault else '-Wall', '-march=x86-64-v3', f'-I{d}',
                        f'-I{ROOT / "runtime"}', str(ROOT / 'tests' / 'nvn_maps_check.c'), '-o', str(exe)], check=True)
        try:
            p = subprocess.run([str(exe)], capture_output=True, text=True, timeout=60)
        except subprocess.TimeoutExpired:
            return 'does not end'
        return '' if p.returncode == 0 else p.stdout.strip() or f'stopped with {p.returncode}'


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--clang', default='C:/msys64/ucrt64/bin/clang.exe')
    a = ap.parse_args()
    with ThreadPoolExecutor(4) as pool:
        plain, *found = pool.map(lambda f: run(a.clang, f), [None, *FAULTS])
    if plain:
        raise SystemExit(f'nvn maps: {plain}')
    missed = [f for f, r in zip(FAULTS, found) if not r]
    if missed:
        raise SystemExit(f'nvn maps: planted faults not found: {missed}')
    print(f'nvn maps: passed, {len(FAULTS)} planted faults found')


if __name__ == '__main__':
    main()
