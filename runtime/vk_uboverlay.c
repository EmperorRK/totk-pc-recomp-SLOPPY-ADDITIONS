#include "vk_uboverlay.h"
#include <string.h>

// The first segment that ends behind lo: with [lo, hi) it is the first that can overlap.
static uint32_t first_behind(const UboOverlay *u, uint64_t lo) {
    uint32_t a = 0, b = u->n;
    while (a < b) {
        uint32_t m = a + (b - a) / 2;
        if (u->seg[m].hi <= lo) a = m + 1;
        else b = m;
    }
    return a;
}

static void recount(UboOverlay *u) {
    u->npending = u->nserve = 0;
    for (uint32_t i = 0; i < u->n; i++) u->npending += u->seg[i].pending, u->nserve += u->seg[i].serves;
}

static void cut_front(UboSeg *s, uint64_t lo) {
    s->src_off += lo - s->lo;
    s->dst_off += lo - s->lo;
    s->lo = lo;
}

void ubo_reset(UboOverlay *u) {
    u->n = u->npending = u->nserve = u->nforeign = 0;
    u->foreign_all = 0;
    u->gen++;
}

int ubo_foreign_hits(const UboOverlay *u, uint64_t lo, uint64_t hi) {
    if (u->foreign_all) return 1;
    for (uint32_t i = 0; i < u->nforeign; i++)
        if (u->foreign[i].lo < hi && lo < u->foreign[i].hi) return 1;
    return 0;
}

int ubo_fits(const UboOverlay *u, uint64_t lo, uint64_t hi) {
    return u->n + 2 <= UBO_SEGS && !ubo_foreign_hits(u, lo, hi);
}

void ubo_put(UboOverlay *u, uint64_t lo, uint64_t hi, void *src, uint64_t src_off, void *dst, uint64_t dst_off) {
    if (lo >= hi) return;
    uint32_t a = first_behind(u, lo), b = a;
    while (b < u->n && u->seg[b].lo < hi) b++;
    // [a, b) overlap the update. What sticks out of it stays: at most the front of the first and the back of the last
    UboSeg keep[3];
    uint32_t k = 0;
    if (a < b && u->seg[a].lo < lo) keep[k] = u->seg[a], keep[k++].hi = lo;
    keep[k++] = (UboSeg){lo, hi, ++u->serial, src_off, dst_off, src, dst, 1, 1};
    if (a < b && u->seg[b - 1].hi > hi) keep[k] = u->seg[b - 1], cut_front(&keep[k++], hi);
    memmove(&u->seg[a + k], &u->seg[b], sizeof u->seg[0] * (u->n - b));
    memcpy(&u->seg[a], keep, sizeof keep[0] * k);
    u->n = u->n - (b - a) + k;
    recount(u);
    u->gen++;
}

void ubo_retire(UboOverlay *u, uint64_t lo, uint64_t hi) {
    int hit = 0;
    // A whole segment stops serving, not just the bytes in the range: a binding over the rest then reads the real buffer
    // too, which has them once the pending copies are recorded.
    for (uint32_t i = first_behind(u, lo); i < u->n && u->seg[i].lo < hi; i++) hit |= u->seg[i].serves, u->seg[i].serves = 0;
    if (!hit) return;
    recount(u);
    u->gen++;
}

void ubo_foreign(UboOverlay *u, uint64_t lo, uint64_t hi) {
    if (lo >= hi) return;
    if (u->nforeign == UBO_FOREIGN) u->foreign_all = 1;
    else u->foreign[u->nforeign].lo = lo, u->foreign[u->nforeign++].hi = hi;
    ubo_retire(u, lo, hi);
}

int ubo_pending_hits(const UboOverlay *u, uint64_t lo, uint64_t hi) {
    if (!u->npending) return 0;
    for (uint32_t i = first_behind(u, lo); i < u->n && u->seg[i].lo < hi; i++)
        if (u->seg[i].pending) return 1;
    return 0;
}

UboHit ubo_lookup(const UboOverlay *u, uint64_t lo, uint64_t hi, uint64_t align, uint64_t *serial, void **src, uint64_t *off) {
    if (!u->nserve) return UBO_MISS;
    const UboSeg *newest = 0;
    for (uint32_t i = first_behind(u, lo); i < u->n && u->seg[i].lo < hi; i++)
        if (u->seg[i].serves && (!newest || u->seg[i].serial > newest->serial)) newest = &u->seg[i];
    if (!newest) return UBO_MISS;
    *serial = newest->serial;
    if (newest->lo > lo || newest->hi < hi) return UBO_MERGE;
    uint64_t at = newest->src_off + (lo - newest->lo);
    if (align && at % align) return UBO_MERGE;
    *src = newest->src;
    *off = at;
    return UBO_DIRECT;
}

uint32_t ubo_flush(UboOverlay *u, void (*copy)(void *ctx, void *src, uint64_t src_off, void *dst, uint64_t dst_off, uint64_t size),
                   void *ctx) {
    uint32_t calls = 0;
    for (uint32_t i = 0; i < u->n;) {
        const UboSeg *s = &u->seg[i++];
        if (!s->pending) continue;
        uint64_t size = s->hi - s->lo;
        for (; i < u->n; i++) {
            const UboSeg *t = &u->seg[i];
            if (!t->pending || t->src != s->src || t->dst != s->dst || t->src_off != s->src_off + size ||
                t->dst_off != s->dst_off + size) break;
            size += t->hi - t->lo;
        }
        copy(ctx, s->src, s->src_off, s->dst, s->dst_off, size);
        calls++;
    }
    u->n = u->npending = u->nserve = 0;
    u->gen++;
    return calls;
}
