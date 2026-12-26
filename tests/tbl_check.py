"""TBL and TBX of runtime/simd_int.h with every index in every lane (tests/tbl_check.c).

Usage: tbl_check.py [--cc CLANG]
Eight builds: for x86-64-v3 and v2, not optimised and as the lifted code is, with the registers in the Cpu and in C locals.
"""
import sys

from c_programs import ROOT, arguments, build_and_run


def main():
    a = arguments(__doc__).parse_args()
    ways = {f'{level} {opt} {place}': [f'-march=x86-64-{level}', opt, *flags]
            for level in ('v3', 'v2') for opt in ('-O0', '-O1') for place, flags in (('Cpu', []), ('locals', ['-DRT_VLOCALS']))}
    return build_and_run(a.cc, ways, [ROOT / 'tests/tbl_check.c', ROOT / 'runtime/simd_lib.c'])


if __name__ == '__main__':
    sys.exit(main())
