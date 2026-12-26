"""The FP operations of runtime/simd_fp.h against Arm's rules in whole numbers (tests/fp_ops_check.c).

Usage: fp_ops_check.py [--cc CLANG] [--rounds N]
Four builds: with every result exact, and as the game is built (RT_FPNATIVE), each for x86-64-v3 and for v2 with the
software fma of runtime/fma.c.
"""
import sys

from c_programs import ROOT, arguments, build_and_run


def main():
    parser = arguments(__doc__)
    parser.add_argument('--rounds', type=int, default=20000, help='of six or eight results, per operation, FPCR and precision')
    a = parser.parse_args()
    ways = {f'{level} {form}': [f'-march=x86-64-{level}', opt, *flags]
            for level, opt in (('v3', '-O2'), ('v2', '-O1'))
            for form, flags in (('exact', []), ('native', ['-O1', '-DRT_FPNATIVE', '-DNATIVE']))}
    return build_and_run(a.cc, ways, [ROOT / 'tests/fp_ops_check.c', ROOT / 'runtime/fma.c'], [a.rounds])


if __name__ == '__main__':
    sys.exit(main())
