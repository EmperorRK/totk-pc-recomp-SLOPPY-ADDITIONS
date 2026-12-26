// last_block.c: the limits of each rule, on both sides.
#include "../runtime/last_block.h"
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do { if (!(x)) printf("line %d: %s\n", __LINE__, #x), exit(1); } while (0)

// One word of 24 changed from `then` to `now`
static LbkAnswer one(int word, float then, float now, LbkRule rule) {
    float a[24], b[24];
    for (int i = 0; i < 24; i++) a[i] = b[i] = (float)i * 0.5f - 3;
    a[word] = now, b[word] = then;
    return lbk_compare(a, b, sizeof a, rule);
}
static int most(int word, float then, float limit, LbkRule rule) {      // the limit holds, both ways and no further
    float in = limit * 0.999f, out = limit * 1.001f;
    return one(word, then, then + in, rule) == LBK_MOVED && one(word, then, then - in, rule) == LBK_MOVED &&
           one(word, then, then + out, rule) == LBK_OTHER && one(word, then, then - out, rule) == LBK_OTHER;
}
static LbkAnswer bits(uint32_t now, uint32_t then) {
    uint32_t a[4] = {1, 2, 3, now}, b[4] = {1, 2, 3, then};
    return lbk_compare(a, b, 16, LBK_WORDS);
}

int main(void) {
    for (int w = 0; w < 24; w++) {
        for (LbkRule r = LBK_WORDS; r <= LBK_PLACED; r++) CHECK(one(w, 5, 5, r) == LBK_SAME);
        CHECK(most(w, 2.5f, 1, LBK_WORDS) && most(w, 25, 2.5f, LBK_WORDS) && most(w, -25, 2.5f, LBK_WORDS) && most(w, 3000, 4, LBK_WORDS));
        if (w % 4 == 3) {
            CHECK(most(w, 2.5f, 1, LBK_TURNED) && most(w, -100, 10, LBK_TURNED) && most(w, 3000, 16, LBK_TURNED));
            CHECK(most(w, 2.5f, 1000, LBK_PLACED) && most(w, 90000, 1000, LBK_PLACED));
        } else {
            CHECK(most(w, 0.7f, 2.5f, LBK_TURNED) && most(w, 500, 2.5f, LBK_TURNED));
            CHECK(one(w, 1, 1e30f, LBK_PLACED) == LBK_MOVED);
        }
    }
    // No floats, or not in both: integers, zeros, infinities. They still count as a change
    uint32_t big = 0x7f7fffff, one_f = 0x3f800000;
    CHECK(bits(7, 700000) == LBK_MOVED && bits(0, big) == LBK_MOVED && bits(big, 0) == LBK_MOVED && bits(0x80000000, big) == LBK_MOVED);
    CHECK(bits(0x7f800000, one_f) == LBK_MOVED && bits(one_f, 0x7fc00000) == LBK_MOVED && bits(0xffffffff, one_f) == LBK_MOVED);
    CHECK(bits(big, one_f) == LBK_OTHER && bits(0xbf800000, 0x41200000) == LBK_OTHER);
    // What lies behind is not looked at
    uint32_t a[5] = {1, 2, 3, 4, one_f}, b[5] = {1, 2, 3, 4, big};
    CHECK(lbk_compare(a, b, 16, LBK_WORDS) == LBK_SAME && lbk_compare(a, b, 20, LBK_WORDS) == LBK_OTHER);
    puts("last_block: ok");
    return 0;
}
