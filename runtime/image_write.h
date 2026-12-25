// Writes into the game's main module as it lies in memory (mods_exefs.c, cheat_vm.c). Its read-only data is sealed when
// the game starts; a sealed page is opened for its part of the write only.
#pragma once
#include <stdint.h>
#include <string.h>

#include "platform/platform.h"

// The protection of a stretch of memory, kept for the next write near it: asking the system takes longer than writing.
// Only while nothing else changes protections. {0} knows nothing yet.
typedef struct { uint64_t from, to; int prot; } ImageStretch;

static inline int image_prot(ImageStretch *s, uint64_t at, uint64_t limit) {
    if (at < s->from || at >= s->to) {
        s->from = at;
        s->prot = plat_mem_state(at, limit, &s->to);
    }
    return s->prot;
}

// 0 at the first page that can be neither read nor written, with what lies before it written. The stretch may reach up to
// limit.
static inline int image_write(ImageStretch *s, uint64_t limit, uint64_t at, const void *from, uint64_t n) {
    enum { PAGE = 0x1000 };
    for (const uint8_t *src = from; n;) {
        uint64_t page = at & ~(uint64_t)(PAGE - 1), part = page + PAGE - at;
        int prot = image_prot(s, page, limit);
        if (part > n) part = n;
        if (prot != PLAT_PROT_RW && (prot != PLAT_PROT_READ || !plat_mem_protect(page, PAGE, PLAT_PROT_RW))) return 0;
        memcpy((void *)(uintptr_t)at, src, (size_t)part);
        if (prot == PLAT_PROT_READ && !plat_mem_protect(page, PAGE, PLAT_PROT_READ)) return 0;
        at += part, src += part, n -= part;
    }
    return 1;
}
