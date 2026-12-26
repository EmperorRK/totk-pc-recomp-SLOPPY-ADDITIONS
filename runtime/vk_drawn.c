// Which frames drew into a render target: see vk_drawn.h.
#include "vk_drawn.h"

#include "platform/platform.h"

// The game draws into some hundred targets a frame. A place is looked for in one row of the table; a new target takes the
// place in its row that was drawn into longest ago, so a target of every frame is never pushed out by those of one
// frame. With one place for each hash a few of them were, each frame, and their draws waited as if made only once.
#define ROWS 512u
#define PLACES 8
typedef struct { uint64_t image; uint32_t level, slice; uint64_t last, before; } Drawn;   // before: the frame before last
static Drawn table[ROWS][PLACES];
static PlatMutex lock = PLAT_MUTEX_INIT;

static Drawn *place(uint64_t image, uint32_t level, uint32_t slice, int make) {
    uint64_t h = (image + slice) * 0x9E3779B97F4A7C15ull;
    h = (h ^ h >> 29 ^ level) * 0xBF58476D1CE4E5B9ull;
    Drawn *row = table[(h >> 32) % ROWS], *oldest = row;
    for (Drawn *d = row; d < row + PLACES; d++) {
        if (d->image == image && d->level == level && d->slice == slice) return d;
        if (d->last < oldest->last) oldest = d;
    }
    if (!make) return NULL;
    *oldest = (Drawn){image, level, slice, 0, 0};
    return oldest;
}

void drawn_note(VkImage image, uint32_t level, uint32_t slice, uint64_t frame) {
    plat_mutex_lock(&lock);
    Drawn *d = place((uint64_t)(uintptr_t)image, level, slice, 1);
    if (d->last != frame) d->before = d->last, d->last = frame;
    plat_mutex_unlock(&lock);
}

uint64_t drawn_before(VkImage image, uint32_t level, uint32_t slice, uint64_t frame) {
    plat_mutex_lock(&lock);
    const Drawn *d = place((uint64_t)(uintptr_t)image, level, slice, 0);
    uint64_t f = !d ? 0 : d->last < frame ? d->last : d->before;
    plat_mutex_unlock(&lock);
    return f;
}
