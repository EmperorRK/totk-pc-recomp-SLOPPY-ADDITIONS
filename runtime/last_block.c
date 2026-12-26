// The limits were found in play on 1.2.1 and 1.4.3, by the vectors' error against the picture (TOTK_MV_CHECK):
// - Places in the world are in the thousands. A tenth of that would let the object a few metres on pass for this one, hence the
//   most of 4; nothing moves that far in a frame but what the matrix rules are for.
// - A bone turns by up to half a turn between two frames at 30 fps (a galloping horse's legs 60 to 120 degrees), which
//   moves a word of its rotation by up to 2. With at most 1 there, 14 % of all bone blocks were refused; those limbs got the
//   camera's motion and frame generation drew them twice.
// - Bones of scaled skeletons pass 2.5, and good copies had moved 30 to 300 units. Where only one block can be meant, all
//   there is to refuse is a teleport or a block that went to a new object.
#include "last_block.h"
#include <math.h>
#include <stdint.h>
#include <string.h>

typedef struct { float least, most; } Limit;    // of a tenth of the old value
static const struct { Limit turn, place; } RULE[] = {
    [LBK_WORDS]  = {{1, 4}, {1, 4}},
    [LBK_TURNED] = {{2.5f, 2.5f}, {1, 16}},
    [LBK_PLACED] = {{INFINITY, INFINITY}, {1000, 1000}},
};

static int ordinary(uint32_t bits) {
    uint32_t exponent = bits >> 23 & 0xff;
    return exponent && exponent != 0xff;
}

// Only for ordinary floats: arithmetic on the denormals that small integers look like is a hundred times slower.
static int beyond(uint32_t now, uint32_t then, Limit l) {
    float a, b;
    memcpy(&a, &now, 4), memcpy(&b, &then, 4);
    float most = 0.1f * fabsf(b);
    most = most < l.least ? l.least : most > l.most ? l.most : most;
    return fabsf(a - b) > most;
}

LbkAnswer lbk_compare(const void *now, const void *then, size_t bytes, LbkRule rule) {
    const uint32_t *a = now, *b = then;
    if (!memcmp(now, then, bytes)) return LBK_SAME;
    for (size_t i = 0; i < bytes / 4; i++)
        if (a[i] != b[i] && ordinary(a[i]) && ordinary(b[i]) && beyond(a[i], b[i], i % 4 == 3 ? RULE[rule].place : RULE[rule].turn))
            return LBK_OTHER;
    return LBK_MOVED;
}
