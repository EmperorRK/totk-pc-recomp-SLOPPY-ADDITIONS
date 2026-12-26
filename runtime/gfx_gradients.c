// A sample with gradients says how the texture coordinates change from pixel to pixel. The game gives that to its TXD
// instruction one coordinate after the other: u along x, u along y, v along x, v along y. Ryujinx's translator takes the
// four for (u, v) along x and (u, v) along y, which is what SPIR-V wants, so two of them end up in each other's place.
// The terrain samples this way: ground that is turned across the screen got too fine a mip level, and patches of it
// crawled (docs/maxwell.md 2.13).
//
// The translator makes each gradient right before the sample, from two values:
//   %x = OpCompositeConstruct %pair %a %b      %y = OpCompositeConstruct %pair %c %d      OpImageSample... Grad %x %y
// Here such a sample gets two pairs of its own, (a, c) and (b, d). The old ones stay for whoever else uses them.
#include "gfx_gradients.h"

#include <stdlib.h>
#include <string.h>

enum { HEADER = 5, BOUND = 3 };                     // words before the first instruction; which of them has the end of the ids
enum { COMPOSITE = 80, SAMPLE_EXPLICIT = 88 };      // OpCompositeConstruct, OpImageSampleExplicitLod
enum { TYPE = 1, ID = 2, FIRST = 3, SECOND = 4, PAIR_WORDS = 5 };                       // a pair's words
enum { OPERANDS = 5, GRAD_X = 6, GRAD_Y = 7, SAMPLE_WORDS = 8, GRAD_ALONE = 4 };        // a sample's, at least
enum { MOST_IDS = 1 << 20 };                        // more than any shader has

typedef struct { uint64_t sample; uint32_t x, y; } Hit;     // where the sample and its two pairs begin

static uint32_t *put_pair(uint32_t *to, uint32_t type, uint32_t id, uint32_t first, uint32_t second) {
    const uint32_t pair[PAIR_WORDS] = {PAIR_WORDS << 16 | COMPOSITE, type, id, first, second};
    memcpy(to, pair, sizeof pair);
    return to + PAIR_WORDS;
}

static uint32_t *change(const uint32_t *w, uint64_t words, const Hit *hit, int n) {
    uint32_t *fixed = malloc((words + (uint64_t)n * 2 * PAIR_WORDS) * sizeof *fixed), *to = fixed, id = w[BOUND];
    if (!fixed) return NULL;
    uint64_t from = 0;
    for (int i = 0; i < n; i++, id += 2) {
        const uint32_t *x = w + hit[i].x, *y = w + hit[i].y;
        const uint64_t before = hit[i].sample - from;
        memcpy(to, w + from, before * sizeof *w), to += before;
        to = put_pair(to, x[TYPE], id, x[FIRST], y[FIRST]);
        to = put_pair(to, x[TYPE], id + 1, x[SECOND], y[SECOND]);
        memcpy(to, w + hit[i].sample, SAMPLE_WORDS * sizeof *w);
        to[GRAD_X] = id, to[GRAD_Y] = id + 1, to += SAMPLE_WORDS;
        from = hit[i].sample + SAMPLE_WORDS;
    }
    memcpy(to, w + from, (words - from) * sizeof *w);
    fixed[BOUND] = id;
    return fixed;
}

int gfx_gradients(const uint32_t *w, uint64_t words, uint32_t **fixed, uint64_t *fixed_words) {
    if (words < HEADER || words > UINT32_MAX) return 0;
    const uint32_t ids = w[BOUND] < MOST_IDS ? w[BOUND] : MOST_IDS;
    uint32_t *pair = calloc(ids + 1, sizeof *pair);         // by id: where the pair is made, 0: it is none
    Hit *hit = NULL;
    int n = 0, room = 0, whole = pair != NULL;
    for (uint64_t i = HEADER, size; whole && i < words; i += size) {
        const uint32_t *op = w + i, code = *op & 0xffff;
        size = *op >> 16;
        if (!size || size > words - i) whole = 0;           // not SPIR-V: leave it alone
        else if (code == COMPOSITE && size == PAIR_WORDS && op[ID] < ids) pair[op[ID]] = (uint32_t)i;
        else if (code == SAMPLE_EXPLICIT && size >= SAMPLE_WORDS && op[OPERANDS] == GRAD_ALONE && op[GRAD_X] < ids && op[GRAD_Y] < ids) {
            const uint32_t x = pair[op[GRAD_X]], y = pair[op[GRAD_Y]];
            if (!x || !y || w[x + TYPE] != w[y + TYPE]) continue;
            if (n == room) {
                Hit *more = realloc(hit, (size_t)(room = room * 2 + 8) * sizeof *hit);
                if (!more) { whole = 0; break; }
                hit = more;
            }
            hit[n++] = (Hit){i, x, y};
        }
    }
    uint32_t *made = whole && n ? change(w, words, hit, n) : NULL;
    free(pair), free(hit);
    if (!made) return 0;
    *fixed = made, *fixed_words = words + (uint64_t)n * 2 * PAIR_WORDS;
    return n;
}
