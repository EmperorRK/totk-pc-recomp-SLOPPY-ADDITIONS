// Reads an event flow file (Event/EventFlow/*.bfevfl) in memory: names and the parameters of its events. Used by the
// parts that change numbers in the file the game is served (quick_travel.c, house_flow.c). Every read is checked
// against the file's size; the functions return 0 when one would leave it.
//
// Layout: the file header has the number of flowcharts at +0x20 and their table at +0x28. A flowchart has its actors
// (0x38 bytes each) and events (0x28 bytes each). An event's type is at +8 (0 an action, 1 a switch), its actor at
// +0xc, the number of the actor's action or query at +0xe and its parameters at +0x10.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef struct { uint8_t *p; size_t n; } EventFlow;

static inline int flow_rd(const EventFlow *f, uint64_t off, void *out, size_t size) {
    if (off > f->n || f->n - off < size) return 0;
    memcpy(out, f->p + off, size);
    return 1;
}
static inline int flow_rd16(const EventFlow *f, uint64_t off, uint16_t *v) { return flow_rd(f, off, v, 2); }
static inline int flow_rd64(const EventFlow *f, uint64_t off, uint64_t *v) { return flow_rd(f, off, v, 8); }

// The length-prefixed string at off equals want.
static inline int flow_is_name(const EventFlow *f, uint64_t off, const char *want) {
    uint16_t len;
    size_t w = strlen(want);
    return flow_rd16(f, off, &len) && len == w && off + 2 <= f->n && f->n - (off + 2) >= w &&
           !memcmp(f->p + off + 2, want, w);
}

// The value of the parameter key in the container at params: its offset, 0 when the container lacks it, and its type
// (2 an integer, 4 a float, 5 a string). At least 4 bytes lie at the offset.
static inline int flow_param(const EventFlow *f, uint64_t params, const char *key, uint64_t *value, uint8_t *type) {
    uint8_t kind;
    uint16_t items;
    uint64_t dic;
    *value = 0;
    if (!params) return 1;
    if (!flow_rd(f, params, &kind, 1) || !flow_rd16(f, params + 2, &items) || !flow_rd64(f, params + 8, &dic)) return 0;
    if (kind != 1) return 1;   // not a container of named values
    for (uint32_t i = 0; i < items; i++) {
        uint64_t name, item;   // the dictionary's entry 0 is its root
        if (!flow_rd64(f, dic + 8 + 16 * ((uint64_t)i + 1) + 8, &name) ||
            !flow_rd64(f, params + 16 + 8 * (uint64_t)i, &item))
            return 0;
        if (!flow_is_name(f, name, key)) continue;
        if (!flow_rd(f, item, type, 1) || item > f->n || f->n - item < 20) return 0;
        *value = item + 16;
        return 1;
    }
    return 1;
}
