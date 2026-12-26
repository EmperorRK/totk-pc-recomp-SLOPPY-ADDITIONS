// Decodes large ASTC pictures on several threads. A picture is cut into strips of whole block rows, and a strip is a
// picture of its own to astc_decode_ldr, so the bytes cannot differ from one thread's. The helpers and the caller take
// strips until none is left. One picture at a time: who comes while another is in the works does theirs alone.
#include "host.h"
#include "platform/platform.h"
#include "tex.h"

enum {
    SMALL = 1024,       // blocks: up to here waking the helpers takes about as long as the work itself
    MAX_THREADS = 8,    // the caller is one of them
    SPARE = 2,          // hardware threads left to the thread that renders and the game's main one
    STRIPS = 4,         // for each thread, as some blocks take longer than others
};

typedef struct {
    const uint8_t *blocks;
    uint8_t *texels;
    uint32_t width, height, bw, bh;
    bool srgb;
    uint32_t strip;     // block rows of one
} Picture;

static PlatOnce started = PLAT_ONCE_INIT;
static int helpers;
static PlatMutex lock = PLAT_MUTEX_INIT;        // for all below
static PlatCond more = PLAT_COND_INIT, done = PLAT_COND_INIT;
static Picture now;
static bool taken;                              // now is somebody's
static uint32_t next, strips, unfinished;       // of its strips

static void decode_strip(const Picture *p, uint32_t i) {
    const uint32_t first = i * p->strip * p->bh, left = p->height - first, rows = p->strip * p->bh;
    const size_t blocks_before = (size_t)i * p->strip * ((p->width + p->bw - 1) / p->bw);
    astc_decode_ldr(p->blocks + 16 * blocks_before, p->width, left < rows ? left : rows, p->bw, p->bh, p->srgb,
                    p->texels + 4 * (size_t)first * p->width);
}

// Takes strips until none is left. With the lock held, which it gives up during the work.
static void take_strips(void) {
    while (next < strips) {
        const Picture p = now;
        const uint32_t i = next++;
        plat_mutex_unlock(&lock);
        decode_strip(&p, i);
        plat_mutex_lock(&lock);
        if (!--unfinished) plat_cond_signal(&done);
    }
}

static void helper(void *arg) {
    (void)arg;
    plat_mutex_lock(&lock);
    for (;; plat_cond_wait(&more, &lock)) take_strips();
}

static void start(void *arg) {
    (void)arg;
    int threads = (int)plat_cpu_usable() - SPARE;
    if (threads > MAX_THREADS) threads = MAX_THREADS;
    while (helpers < threads - 1 && plat_thread_spawn(helper, NULL, "astc", 0)) helpers++;
    rt_log("tex_astc: %d ASTC decode workers", helpers);
}

static bool take_picture(void) {
    plat_mutex_lock(&lock);
    const bool mine = !taken;
    taken = true;
    if (!mine) plat_mutex_unlock(&lock);
    return mine;
}

void astc_decode_ldr_mt(const uint8_t *blocks, uint32_t width, uint32_t height, uint32_t bw, uint32_t bh, bool srgb,
                        uint8_t *rgba_out) {
    if (!bw || !bh) return;
    const uint32_t rows = (height + bh - 1) / bh;
    const bool large = (uint64_t)((width + bw - 1) / bw) * rows >= SMALL;
    if (large) plat_once(&started, start, NULL);
    if (!large || !helpers || !take_picture()) {
        astc_decode_ldr(blocks, width, height, bw, bh, srgb, rgba_out);
        return;
    }
    const uint32_t wanted = STRIPS * (uint32_t)(helpers + 1), strip = rows > wanted ? rows / wanted : 1;
    now = (Picture){blocks, rgba_out, width, height, bw, bh, srgb, strip};
    next = 0, strips = unfinished = (rows + strip - 1) / strip;
    plat_cond_broadcast(&more);
    take_strips();
    while (unfinished) plat_cond_wait(&done, &lock);
    taken = false;
    plat_mutex_unlock(&lock);
}
