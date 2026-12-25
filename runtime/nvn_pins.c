// Texture copies for recordings.
//
// On the console a recorded command holds everything the GPU needs, and the game may reuse the NVNtexture object at
// once; it does so for its transient targets in every frame. A record here names a texture instead of holding it, so it
// names a copy made for the purpose: a pin, one per texture and Initialize (tex_t.serial). The back end reads pins like
// any tex_t.
//
// A pin counts the recordings that name it, finished or not. It cannot go as soon as that falls to 0: the replay keeps
// the current targets from one submission to the next and compares them by address, so a new texture at a reused address
// would pass for the old one. Pins without a reference wait in a list in the order they lost it; NVN_PIN_AGE submissions
// later the thread that replays takes them out, except the ones it says it still compares with.
#include <stdlib.h>
#include <string.h>

#include "nvn_hmap.h"
#include "nvn_recording.h"
#include "platform/platform.h"

typedef struct Pin Pin;
struct Pin {
    tex_t tex;                                   // first: a record's pointer to it is a pointer to the pin
    Pin *before, *after;                         // the list of unused pins
    uint64_t since;                              // the submission it became unused at
    uint32_t refs;
};
static PlatMutex lock = PLAT_MUTEX_INIT;         // shared: the map; exclusive: the map, the list, refs from and to 0
static nvn_hmap by_serial = {.klen = sizeof(uint64_t)};
static Pin *unused_first, *unused_last;
static uint64_t live, waiting, freed;

static Pin *pin_of(const tex_t *t) { return (Pin *)(uintptr_t)t; }

static void wait_begin(Pin *p, uint64_t now) {   // lock held, here and in the next
    p->since = now;
    p->before = unused_last;
    p->after = NULL;
    *(unused_last ? &unused_last->after : &unused_first) = p;
    unused_last = p;
    waiting++;
}
static void wait_end(Pin *p) {
    *(p->before ? &p->before->after : &unused_first) = p->after;
    *(p->after ? &p->after->before : &unused_last) = p->before;
    waiting--;
}

// Moves refs by step unless it is or would become 0.
static int count(Pin *p, uint32_t step) {
    uint32_t n = __atomic_load_n(&p->refs, __ATOMIC_RELAXED);
    while (n && n + step)
        if (__atomic_compare_exchange_n(&p->refs, &n, n + step, 1, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) return 1;
    return 0;
}

const tex_t *pin_take(const NVNtexture *texture) {
    if (!texture) return NULL;
    const tex_t *t = (const tex_t *)texture;
    uint64_t serial = t->serial;
    if (!serial) rt_fatal("nvn: a recording references the uninitialized texture object %p", (const void *)t);
    plat_mutex_lock_shared(&lock);
    Pin *p = nvn_hm_get(&by_serial, &serial);
    int have = p && count(p, 1);
    plat_mutex_unlock_shared(&lock);
    if (have) return &p->tex;
    plat_mutex_lock(&lock);
    p = nvn_hm_get(&by_serial, &serial);         // another thread may have been faster
    if (!p) {
        p = malloc(sizeof *p);
        if (!p) rt_fatal("nvn: no memory for a texture copy");
        p->tex = *t;
        p->refs = 0;
        nvn_hm_put(&by_serial, &serial, p);
        live++;
    } else if (!p->refs) {
        wait_end(p);
    }
    __atomic_fetch_add(&p->refs, 1, __ATOMIC_ACQ_REL);
    plat_mutex_unlock(&lock);
    return &p->tex;
}

void pin_share(const tex_t *pin) { __atomic_fetch_add(&pin_of(pin)->refs, 1, __ATOMIC_ACQ_REL); }

void pin_drop(const tex_t *pin) {
    Pin *p = pin_of(pin);
    if (count(p, -1u)) return;
    plat_mutex_lock(&lock);
    if (!__atomic_sub_fetch(&p->refs, 1, __ATOMIC_ACQ_REL)) wait_begin(p, nvn_submit_count());
    plat_mutex_unlock(&lock);
}

void nvn_pins_sweep(uint64_t now, const tex_t *const *keep, int nkeep) {
    static uint64_t told;
    if (now < NVN_PIN_AGE) return;
    plat_mutex_lock(&lock);
    // A thousand at a time is far more than a submission leaves behind, and bounds how long recording threads wait.
    for (int n = 0; n < 1024 && unused_first && unused_first->since <= now - NVN_PIN_AGE; n++) {
        Pin *p = unused_first;
        int current = 0;
        for (int i = 0; i < nkeep; i++) current |= keep[i] == &p->tex;
        wait_end(p);
        if (current) {
            wait_begin(p, now);
            continue;
        }
        nvn_hm_del(&by_serial, &p->tex.serial);
        free(p);
        live--;
        freed++;
    }
    int tell = now / 7200 != told;
    told = now / 7200;
    uint64_t n[3] = {live, waiting, freed};
    plat_mutex_unlock(&lock);
    if (tell)
        rt_log("nvn: texture copies at submit %llu: %llu live, %llu of them unused, %llu freed so far", (unsigned long long)now,
               (unsigned long long)n[0], (unsigned long long)n[1], (unsigned long long)n[2]);
}

void nvn_pins_stats(uint64_t *n_live, uint64_t *n_freed) {
    plat_mutex_lock_shared(&lock);
    *n_live = live;
    *n_freed = freed;
    plat_mutex_unlock_shared(&lock);
}
