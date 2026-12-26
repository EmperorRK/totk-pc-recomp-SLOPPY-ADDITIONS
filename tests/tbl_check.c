// TBL and TBX (runtime/simd_int.h sv_tbl): every index in every lane, for tables of one to four registers and both sizes.
// Built and run by tests/tbl_check.py.
//
// The bytes of the registers are numbered, so a wrong byte in the result says where it came from. A byte can hold half of
// such a number (512 bytes in 32 registers), so each case runs twice, with the lower and with the upper part.
#include <stdio.h>
#include <string.h>

#include "cpu.h"

typedef struct { uint8_t byte[32][16]; } Registers;

static uint8_t tag(int r, int i, int upper) {
    int number = r * 16 + i;
    return (uint8_t)(upper ? 0xa0 | number >> 5 : number);
}

// The lifted form: sizes and registers are constants there, so that clang folds the choice away. Here they are not, which
// asks the same of the macro.
static void lookup(Cpu *c, unsigned in_locals, int Q, int more, int extend, int d, int n, int m) {
#ifdef RT_VLOCALS
    // Registers of VMASK live in vr. The other copy of each is spoiled, so reading or writing the wrong one shows.
    unsigned VMASK = in_locals, written = 0, *vdp = &written;
    u128 vr[32], spoiled = (u128)0x5bad5bad5bad5badull << 64 | 0x5bad5bad5bad5badull;
    for (int r = 0; r < 32; r++) {
        vr[r] = VMASK >> r & 1 ? c->v[r] : spoiled;
        if (VMASK >> r & 1) c->v[r] = spoiled;
    }
    sv_tbl(c, Q, more, extend, d, n, m);
    int kept = written == 1u << d;   // and this is how the rest of the function learns which one to store
    for (int r = 0; r < 32; r++) {
        u128 *unused = VMASK >> r & 1 ? &c->v[r] : &vr[r];
        kept &= *unused == spoiled;
        if (VMASK >> r & 1) c->v[r] = vr[r];
    }
    if (!kept) c->v[d] = ~c->v[d];
#else
    (void)in_locals;
    sv_tbl(c, Q, more, extend, d, n, m);
#endif
}

int main(void) {
    static Cpu c;
    static const unsigned LOCALS[] = {0, ~0u, 0x55555555, 0xffff0000, 0x000ff00f};
    long cases = 0, wrong = 0;
    for (int form = 0; form < 16; form++) {
        int Q = form & 1, extend = form >> 1 & 1, more = form >> 2;
        for (int n = 0; n < 32; n++) {
            // The destination and the index: apart, the same, and one of the table's registers
            const int at[][2] = {{n + 9, n + 17}, {n + 9, n + 9}, {n, n + 12}, {n + more, n + 21}, {n + 14, n}, {n + 14, n + more}, {n, n}};
            for (unsigned pair = 0; pair < sizeof at / sizeof *at; pair++) {
                int d = at[pair][0] & 31, m = at[pair][1] & 31;
                for (int first = 0; first < 256; first += pair ? 5 : 1)
                    for (int upper = 0; upper < 2; upper++) {
                        Registers now, want;
                        for (int r = 0; r < 32; r++)
                            for (int i = 0; i < 16; i++) now.byte[r][i] = tag(r, i, upper);
                        for (int i = 0; i < 16; i++) now.byte[m][i] = (uint8_t)(first + 37 * i);   // an odd step: all in every lane
                        want = now;
                        for (int i = 0; i < 16; i++) {
                            int index = now.byte[m][i], inside = index < 16 * (more + 1);
                            want.byte[d][i] = i >= (Q ? 16 : 8) ? 0 : inside ? now.byte[(n + index / 16) & 31][index % 16] : extend ? now.byte[d][i] : 0;
                        }
                        memcpy(c.v, &now, sizeof now);
                        lookup(&c, LOCALS[(first + n) % 5], Q, more, extend, d, n, m);
                        cases++;
                        if (memcmp(c.v, &want, sizeof want) && wrong++ < 20) {
                            printf("%s v%d.%s, {v%d, %d more}, v%d, first index %02x:", extend ? "TBX" : "TBL", d, Q ? "16b" : "8b", n, more, m, first);
                            for (int r = 0; r < 32; r++)
                                for (int i = 0; i < 16; i++)
                                    if (((uint8_t *)&c.v[r])[i] != want.byte[r][i])
                                        printf(" v%d[%d]=%02x not %02x", r, i, ((uint8_t *)&c.v[r])[i], want.byte[r][i]);
                            printf("\n");
                        }
                    }
            }
        }
    }
    printf("%ld lookups, %ld wrong\n", cases, wrong);
    return wrong != 0;
}
