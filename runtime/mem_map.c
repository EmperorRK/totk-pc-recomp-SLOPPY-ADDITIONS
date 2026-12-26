// The list of memory blocks (mem_map.h): a sorted array of their starts. The game has some hundreds of blocks and changes them
// a few times a second while it plays, so moving the rest of the array for a change costs nothing.
#include "mem_map.h"

#include <stdlib.h>
#include <string.h>

int map_init(MemMap *m, uint64_t end, MemKind kind) {
    *m = (MemMap){.list = malloc(64 * sizeof *m->list), .count = 1, .room = 64, .end = end};
    if (!m->list) return 0;
    m->list[0] = (struct MemStart){0, kind};
    return 1;
}

// The last block that starts at or before a
static uint32_t index_of(const MemMap *m, uint64_t a) {
    uint32_t low = 0, high = m->count;   // it is in [low, high)
    while (high - low > 1) {
        uint32_t middle = low + (high - low) / 2;
        if (m->list[middle].at <= a) low = middle;
        else high = middle;
    }
    return low;
}

static uint64_t end_of(const MemMap *m, uint32_t i) { return i + 1 < m->count ? m->list[i + 1].at : m->end; }

MemBlock map_find(const MemMap *m, uint64_t a) {
    uint32_t i = index_of(m, a);
    return (MemBlock){m->list[i].at, end_of(m, i), m->list[i].kind};
}

int map_set(MemMap *m, uint64_t at, uint64_t end, MemKind kind) {
    if (m->count + 2 > m->room) {
        void *list = realloc(m->list, 2 * (size_t)m->room * sizeof *m->list);
        if (!list) return 0;
        m->list = list;
        m->room *= 2;
    }
    // What replaces the blocks first to last: what is left of the first one, the new block, what is left of the last one
    uint32_t first = index_of(m, at), last = index_of(m, end - 1), n = 0;
    struct MemStart put[3], before = m->list[first], after = m->list[last];
    uint64_t rest = end_of(m, last);
    if (before.at < at) put[n++] = before;
    else if (first) before = m->list[first - 1];   // for the comparison only
    if (before.at >= at || !same_kind(before.kind, kind)) put[n++] = (struct MemStart){at, kind};
    if (end < rest) {
        if (!same_kind(after.kind, kind)) put[n++] = (struct MemStart){end, after.kind};
    } else if (last + 1 < m->count && same_kind(m->list[last + 1].kind, kind)) {
        last++;   // the block after it becomes a part of this one
    }
    memmove(&m->list[first + n], &m->list[last + 1], (m->count - last - 1) * sizeof *m->list);
    memcpy(&m->list[first], put, n * sizeof *put);
    m->count += n - (last + 1 - first);
    return 1;
}
