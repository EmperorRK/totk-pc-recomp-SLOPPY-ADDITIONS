// The memory recordings live in.
//
// A scene that loads begins and ends thousands of recordings a second, and two of a frame's take 1 to 2 MiB. The heap
// gets blocks of that size from the system and gives them back, with new zeroed pages each time, so blocks from KEEP_MIN
// on stay here when they are free. When the system has no memory for a moment (a page file that grows, a scene load on
// 16 GB) taking one waits instead of ending the game (oom.c).
#include <stdlib.h>
#include <string.h>

#include "nvn_recording.h"
#include "platform/platform.h"

#define KEEP_MIN ((size_t)32 << 10)
#define KEEP_MAX ((size_t)16 << 20)              // one block
#define KEEP_ALL ((size_t)128 << 20)             // all of them
#define FIRST_MAX ((size_t)4 << 20)              // the largest a recorder starts with
#define FIRST_NEW ((size_t)64 << 10)             // what it starts with when none is kept
enum { KEPT = 24 };

static PlatMutex lock = PLAT_MUTEX_INIT;
static struct { void *block; size_t room; } kept[KEPT];
static int nkept;
static size_t kept_bytes;

// The kept block with min <= room <= max, the smallest or the largest of them; NULL without one.
static void *pick(size_t min, size_t max, int largest, size_t *room) {
    void *block = NULL;
    plat_mutex_lock(&lock);
    int best = -1;
    for (int i = 0; i < nkept; i++) {
        if (kept[i].room < min || kept[i].room > max) continue;
        if (best < 0 || (kept[i].room > kept[best].room) == largest) best = i;
    }
    if (best >= 0) {
        block = kept[best].block;
        *room = kept[best].room;
        kept_bytes -= *room;
        kept[best] = kept[--nkept];
    }
    plat_mutex_unlock(&lock);
    return block;
}

void block_give(void *block, size_t room) {
    if (room >= KEEP_MIN && room <= KEEP_MAX) {
        plat_mutex_lock(&lock);
        if (nkept < KEPT && kept_bytes + room <= KEEP_ALL) {
            kept[nkept].block = block;
            kept[nkept++].room = room;
            kept_bytes += room;
            block = NULL;
        } else if (nkept) {                      // no space: the smaller one goes, it is the cheaper to get again
            int small = 0;
            for (int i = 1; i < nkept; i++)
                if (kept[i].room < kept[small].room) small = i;
            if (kept[small].room < room && kept_bytes - kept[small].room + room <= KEEP_ALL) {
                void *out = kept[small].block;
                kept_bytes += room - kept[small].room;
                kept[small].block = block;
                kept[small].room = room;
                block = out;
            }
        }
        plat_mutex_unlock(&lock);
    }
    free(block);
}

static void *resize(void *block, size_t size) {   // realloc that first gives up what is kept and then waits
    void *p = realloc(block, size);
    if (p) return p;
    for (size_t room; (p = pick(0, SIZE_MAX, 1, &room));) free(p);
    p = rt_realloc_wait(block, size, "nvn: a command recording");
    if (!p) rt_fatal("nvn: no memory for a command recording of %zu bytes", size);
    return p;
}

// A new block of a kept size is made a little larger than asked: the same recording comes again next frame and is
// rarely of exactly the same length.
static size_t rounded(size_t need) { return need < 8 * KEEP_MIN ? need : (need + need / 8 + 0xffff) & ~(size_t)0xffff; }

void *block_try(size_t need, size_t *room) {
    void *block = need >= KEEP_MIN ? pick(need, 2 * need, 0, room) : NULL;
    return block ? block : malloc(*room = rounded(need));
}
void *block_take(size_t need, size_t *room) {
    void *block = block_try(need, room);
    return block ? block : resize(NULL, *room);
}
void *block_first(size_t *room) {
    void *block = pick(FIRST_NEW, FIRST_MAX, 1, room);
    return block ? block : resize(NULL, *room = FIRST_NEW);
}
void *block_grow(void *block, size_t need, size_t *room) {
    size_t size = *room ? *room : FIRST_NEW;
    while (size < need) size *= 2;
    return resize(block, *room = size);
}
