"""SHA-256 (runtime/sha256.c) against Python's: every length around the block edges, fed in pieces of random sizes, with
the CPU's SHA instructions and in plain C.

    python tests/sha256_check.py --cc path/to/clang
"""
import argparse
import hashlib
import random
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
HARNESS = r'''
#include <stdio.h>
#include <stdlib.h>
#ifdef PLAIN   // leave the SHA instructions out
#undef __x86_64__
#endif
#include "sha256.c"
int main(int argc, char **argv) {   // <file>: lines of "<length> <first piece> <step>", the data from a generator
    FILE *f = fopen(argv[1], "r");
    unsigned long n, piece, step;
    static uint8_t data[1 << 20];
    uint32_t x = 1;
    for (size_t i = 0; i < sizeof data; i++) x = x * 1664525u + 1013904223u, data[i] = (uint8_t)(x >> 24);
    if (argc != 2 || !f) return 2;
    while (fscanf(f, "%lu %lu %lu", &n, &piece, &step) == 3) {
        Sha256 s;
        uint8_t out[32];
        sha256_init(&s);
        for (size_t at = 0; at < n; piece += step) {
            size_t k = piece < n - at ? piece : n - at;
            sha256_update(&s, data + at, k);
            at += k;
        }
        sha256_final(&s, out);
        for (int i = 0; i < 32; i++) printf("%02x", out[i]);
        sha256(data, n, out);
        printf(" ");
        for (int i = 0; i < 32; i++) printf("%02x", out[i]);
        printf("\n");
    }
    return 0;
}
'''


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--cc', required=True)
    a = ap.parse_args()
    data, x = bytearray(), 1
    for _ in range(1 << 20):
        x = (x * 1664525 + 1013904223) & 0xffffffff
        data.append(x >> 24)
    rnd = random.Random(3)
    cases = [(n, rnd.randint(1, 80), rnd.randint(0, 9)) for n in range(400)]
    cases += [(rnd.randint(400, 1 << 20), rnd.randint(1, 5000), rnd.randint(0, 999)) for _ in range(200)] + [(1 << 20, 1 << 20, 0)]
    want = [hashlib.sha256(memoryview(data)[:n]).hexdigest() for n, _, _ in cases]
    bad = 0
    with tempfile.TemporaryDirectory(prefix='sha256-') as temp:
        t = Path(temp)
        (t / 'h.c').write_text(HARNESS, encoding='utf-8')
        (t / 'cases').write_text('\n'.join(' '.join(map(str, c)) for c in cases), encoding='utf-8')
        for name, flags in (('as the CPU can', []), ('plain C', ['-DPLAIN'])):
            exe = t / f'{len(flags)}.exe'
            subprocess.run([a.cc, '-O2', '-Wall', '-Wextra', '-Werror', '-Wno-macro-redefined', *flags, '-I', str(ROOT / 'runtime'),
                            str(t / 'h.c'), '-o', str(exe)], check=True)
            got = subprocess.run([str(exe), str(t / 'cases')], check=True, capture_output=True, text=True).stdout.split('\n')[:-1]
            wrong = [c for c, g, w in zip(cases, got, want) if g != f'{w} {w}']
            ok = not wrong and len(got) == len(cases)
            bad += not ok
            print(f'{name}: {len(cases)} messages', 'ok' if ok else f'FAIL {len(wrong)}, first {wrong[:3]}')
    return bad != 0


if __name__ == '__main__':
    sys.exit(main())
