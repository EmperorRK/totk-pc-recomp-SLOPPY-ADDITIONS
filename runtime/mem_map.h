// What the guest's address space holds, as the Switch's kernel keeps it: a list of blocks, one after the other without gaps,
// each with a state, a permission and an attribute. Every memory SVC asks this list and changes it; QueryMemory reads it out.
// It knows nothing of the host's memory (memory.c).
#pragma once
#include <stdint.h>

typedef struct {
    uint8_t state, perm, attr;   // as QueryMemory reports them
    uint64_t owner;              // neighbours that differ only in this one stay apart; the user of the list gives it a meaning
} MemKind;

typedef struct {
    uint64_t at, end;
    MemKind kind;
} MemBlock;

typedef struct {
    struct MemStart { uint64_t at; MemKind kind; } *list;   // ascending; a block goes on to the next one's start
    uint32_t count, room;
    uint64_t end;
} MemMap;

int map_init(MemMap *m, uint64_t end, MemKind kind);                          // one block from 0; 0 without memory
MemBlock map_find(const MemMap *m, uint64_t a);                               // the block that a, below the end, is in
int map_set(MemMap *m, uint64_t at, uint64_t end, MemKind kind);              // not empty; 0 without memory, and nothing changed

static inline int same_kind(MemKind a, MemKind b) {
    return a.state == b.state && a.perm == b.perm && a.attr == b.attr && a.owner == b.owner;
}
// All blocks that lie in [at, end), cut to it: MEM_BLOCKS(&map, b, at, end) use(b.at, b.end, b.kind). The body may change the
// block it is at.
#define MEM_BLOCKS(map, b, from, to)                                                                             \
    for (MemBlock b = map_cut(map, from, to); b.at < b.end; b = map_cut(map, b.end, to))
static inline MemBlock map_cut(const MemMap *m, uint64_t at, uint64_t end) {
    if (at >= end) return (MemBlock){at, at, {0}};
    MemBlock b = map_find(m, at);
    b.at = at;
    if (b.end > end) b.end = end;
    return b;
}
