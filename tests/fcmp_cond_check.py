"""FCMP and the conditional branch behind it, which compares the operands directly (recomp/flags.py fcmp_cond).

Usage: fcmp_cond_check.py [--cc CLANG]
Lifts real instruction words: every form of FCMP and FCMPE with every condition. The C that comes out runs over all pairs
of special numbers and over random ones, with denormal numbers as they are and as zero. Both the flags that the
FCMP leaves and each direct compare have to say what the order of the two numbers says, which the program finds
from their bits. After other instructions there may be no direct compare.
"""
import sys

from c_programs import ROOT, arguments, build_and_run

sys.path.insert(0, str(ROOT / 'recomp'))
import ctext  # noqa: E402
import flags  # noqa: E402
from lifter import lift  # noqa: E402

# For each result of a comparison (equal, less, greater, unordered) NZCV, and the condition codes, 0 (EQ) to 13 (LE), that
# hold: the table "Condition codes" of the Arm manual, in its column for floating point.
CODES = 'EQ NE CS CC MI PL VS VC HI LS GE LT GT LE'.split()
RESULTS = ((0b0110, 'EQ CS PL VC LS GE LE'), (0b1000, 'NE CC MI VC LS LT LE'), (0b0010, 'NE CS PL VC HI GE GT'), (0b0011, 'NE CS PL VS HI LT LE'))

PROGRAM = r'''
#include <stdio.h>
#include "cpu.h"

enum { EQUAL, LESS, GREATER, UNORDERED };
static const unsigned NZCV[] = {%(nzcv)s}, HOLDS[] = {%(holds)s};

// Where number a is among all numbers, as a whole number; the bits of positive numbers are in order already
static int64_t place(uint64_t bits, int width, int flush, int *nan) {
    int fraction = width == 32 ? 23 : 52;
    uint64_t size = bits & ~(1ull << (width - 1)), infinity = ((1ull << (width - 1)) - 1) >> fraction << fraction;
    if (size > infinity) *nan = 1;
    if (flush && !(size >> fraction)) size = 0;
    return bits >> (width - 1) & 1 ? -(int64_t)size : (int64_t)size;
}
static int order(uint64_t a, uint64_t b, int width, int flush) {
    int nan = 0;
    int64_t x = place(a, width, flush, &nan), y = place(b, width, flush, &nan);
    return nan ? UNORDERED : x == y ? EQUAL : x < y ? LESS : GREATER;
}

typedef struct { const char *name; int width, n, m; unsigned (*run)(Cpu *, unsigned *packed); } Form;   // m is -1 for a zero
%(functions)s
static const Form FORM[] = {%(forms)s};

static long pairs, wrong;
static void look(Cpu *c, const Form *f, uint64_t a, uint64_t b, int flush) {
    unsigned packed = 0, above = (unsigned)(pairs * 0x9e3779b1u);
    b = f->m == f->n ? a : f->m < 0 ? 0 : b;
    // What is above the number in the register does not count
    c->v[f->n] = (u128)above << 96 | (f->width == 32 ? (u128)above << 32 | (uint32_t)a : a);
    if (f->m >= 0) c->v[f->m] = (u128)above << 64 | (f->width == 32 ? (uint64_t)~above << 32 | (uint32_t)b : b);
    c->nzcv = ~0ull;
    unsigned direct = f->run(c, &packed);
    int is = order(a, b, f->width, flush);
    pairs++;
    if (direct != HOLDS[is] || packed != HOLDS[is] || c->nzcv != (uint64_t)NZCV[is] << 28)
        if (wrong++ < 20)
            printf("%%s of %%llx and %%llx, flush %%d: NZCV %%llx, conditions by flags %%04x, direct %%04x; right are %%x and %%04x\n", f->name,
                   (unsigned long long)a, (unsigned long long)b, flush, (unsigned long long)c->nzcv >> 28, packed, direct, NZCV[is], HOLDS[is]);
}

int main(void) {
    static const uint32_t PARTS[] = {0, 1, 0x3fffff, 0x400000, 0x7fffff}, EXPONENTS[] = {0, 1, 2, 126, 127, 128, 253, 254, 255};
    static Cpu c;
    uint64_t special[2][90], x = 1;
    int count = 0;
    for (int e = 0; e < 9; e++)
        for (int p = 0; p < 5; p++)
            for (uint64_t negative = 0; negative < 2; negative++) {
                int far = (int)EXPONENTS[e] - 127, wide = EXPONENTS[e] < 3 ? (int)EXPONENTS[e] : EXPONENTS[e] > 250 ? 2047 - 255 + (int)EXPONENTS[e] : 1023 + far;
                special[0][count] = negative << 31 | EXPONENTS[e] << 23 | PARTS[p];
                special[1][count++] = negative << 63 | (uint64_t)wide << 52 | (uint64_t)PARTS[p] << 29 | (PARTS[p] & 1);
            }
    for (int flush = 0; flush < 2; flush++) {
        c.fpcr = flush ? FPCR_FZ : 0;
        rt_fpcr_sync(&c);
        for (unsigned f = 0; f < sizeof FORM / sizeof *FORM; f++) {
            const uint64_t *s = special[FORM[f].width == 64];
            for (int i = 0; i < count; i++)
                for (int j = 0; j < count; j++) look(&c, &FORM[f], s[i], s[j], flush);
            for (int i = 0; i < 20000; i++) {
                x = x * 6364136223846793005ull + 1442695040888963407ull;
                uint64_t a = x ^ x >> 29, b = i & 1 ? a + (x >> 62) - 1 : a * 0x9e3779b97f4a7c15ull;
                look(&c, &FORM[f], FORM[f].width == 32 ? (uint32_t)a : a, FORM[f].width == 32 ? (uint32_t)b : b, flush);
            }
        }
    }
    printf("%%ld pairs with 14 conditions each, %%ld wrong\n", pairs, wrong);
    return wrong != 0;
}
'''


def fcmp(double, zero, signalling, n, m):
    return 0x1e202000 | double << 22 | (0 if zero else m) << 16 | n << 5 | zero << 3 | signalling << 4


def branch(code):
    return lift(0x54000040 | code, 0x1000).cond


def program():
    """The C program for all forms, and what was wrong with the lifter's answers."""
    faults, functions, forms = [], [], []
    for double in 0, 1:
        for zero in 0, 1:
            for signalling in 0, 1:
                for n, m in ((1, 2), (31, 0), (7, 7)):
                    before = lift(fcmp(double, zero, signalling, n, m), 0x1000).open_v
                    name = f'fcmp{"e" * signalling} {"sd"[double]}{n}, {"0" if zero else f"{chr(115 - 15 * double)}{m}"}'
                    direct = [flags.fcmp_cond(before, branch(code)) for code in range(14)]
                    if None in direct:
                        faults.append(f'{name}: no direct compare for {", ".join(c for c, d in zip(CODES, direct) if d is None)}')
                        continue
                    text = [f'static unsigned form{len(forms)}(Cpu *c, unsigned *packed) {{', f'    {ctext.plain(before)}']
                    text += [f'    *packed |= (unsigned)!!({ctext.plain(branch(code))}) << {code};' for code in range(14)]
                    text += ['    unsigned direct = 0;', *(f'    direct |= (unsigned)!!{ctext.plain(d)} << {code};' for code, d in enumerate(direct))]
                    functions.append('\n'.join([*text, '    return direct;', '}']))
                    forms.append(f'{{"{name}", {64 if double else 32}, {n}, {-1 if zero else m}, form{len(forms)}}}')
    for what, word in (('fccmp', 0x1e220420), ('fccmpe', 0x1e620430), ('cmp', 0xeb02003f), ('fadd', 0x1e222820), ('fcsel', 0x1e220c20),
                       ('fcmgt', 0x7ea2e420), ('nop', 0xd503201f)):
        if flags.fcmp_cond(lift(word, 0x1000).open_v, branch(0)) is not None:
            faults.append(f'a direct compare after {what}')
    before = lift(fcmp(0, 0, 0, 1, 2), 0x1000).open_v
    faults += [f'a direct compare for the test {test}' for test in ('1', 'x', f'!{branch(0)}', f'{branch(0)} || {branch(6)}')
               if flags.fcmp_cond(before, test) is not None]
    # Only the compare itself may stand before the test: what comes between may have written the registers it read.
    faults += [f'a direct compare with more code {where} the compare' for where, code in
               (('after', before + ' c->v[1] = 0;'), ('before', 'c->x[0] = 1; ' + before)) if flags.fcmp_cond(code, branch(0)) is not None]
    holds = [sum(1 << CODES.index(c) for c in names.split()) for _, names in RESULTS]
    return PROGRAM % {'nzcv': ', '.join(str(nzcv) for nzcv, _ in RESULTS), 'holds': ', '.join(map(str, holds)),
                      'functions': '\n'.join(functions), 'forms': ',\n    '.join(forms)}, faults


def main():
    a = arguments(__doc__).parse_args()
    text, faults = program()
    print(*faults, sep='\n', end='\n' * bool(faults))
    ways = {f'{level} {opt}': [f'-march=x86-64-{level}', opt] for level, opt in (('v3', '-O0'), ('v3', '-O1'), ('v3', '-O2'), ('v2', '-O1'))}
    return build_and_run(a.cc, ways, [text]) + len(faults)


if __name__ == '__main__':
    sys.exit(main())
