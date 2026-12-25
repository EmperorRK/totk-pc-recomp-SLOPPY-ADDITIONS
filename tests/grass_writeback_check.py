"""The map of cut and flattened grass comes back from the GPU in time, and is never older or newer than it may be.

The game draws the map every frame and reads it in the next one. With the frame wait one frame late (nvn_sync.c), the
newest map is still being drawn when the game wants to read, so runtime/vk_texture.c keeps the picture of the frame
before as well and hands out that one.

Here made-up maps live through thousands of random frames: drawn once or twice a frame, or not at all, written by a
compute shader, written by the game itself, drawn in pieces, next to another texture in the same memory, with the GPU
and the replay any distance behind. Every picture has a number. The test keeps its own account of what happened to a
map, and says from that alone which picture the game's memory has to hold after each write-back.

Usage: grass_writeback_check.py [--cc clang] [--seeds N]
"""
import argparse
import os
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent / 'diff'))
from common import scratch
from runtime_parts import build, cut

WORLD = r'''
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---- what the code under test sees of the rest of the renderer
enum { NVN_FORMAT_RGBA8 = 0x25, NVN_TEXTURE_FLAGS_LINEAR_RENDER_TARGET = 8 };
enum { EAGER_OFF, EAGER_ON, EAGER_CHECK };
enum { WB_SMALL_DEFAULT = 65536, WB_RUN = 16 };
enum { WBN_SKIPPED, WBN_GRASS, WBN_OVER };
enum { PERF_CNT_WB, PERF_CNT_WB_SKIP, COUNTERS };
enum { VK_SUCCESS };
#define VK_WHOLE_SIZE 0
#define RT_KNOB_ON(k) (k)
#define rt_fatal(...) abort()
typedef struct { struct { uint32_t width, height, format, flags; } d; struct { uint64_t size; } L; } tex_t;
typedef struct { uint64_t addr; } VkTexImage;
typedef struct Tex {
    VkTexImage pub;                       // the first member, as in vk_texture.c
    tex_t t;
    int gpu_dirty, run, wr_part;
    uint32_t gpu_gen;
    uint64_t run_frame, gpu_fence, wr_fence, gpu_seq, wb_last;
    struct EagerSnap *eager, *previous;
} Tex;
typedef struct { struct { uint64_t row, wb; uint32_t img, nz; } g; int r; struct { int ib, sa; uint32_t slice; uint8_t *stg; } t; } EagerPart;
static int wb_eager, wb_grass_lag, wb_trace, small_pending, vk_ahead_on, owned_lock;
static uint32_t grass_cut_px;
static uint64_t wb_limit = WB_SMALL_DEFAULT, max_owned, grass_previous_taken;
static struct { int oneshot; } vk_ahead_g;
static struct { uint64_t frames; } gfx_counters;
static Tex *owned[8];
static int nowned;

static uint64_t finished, handed_over, recording;   // the GPU, the replay's frame-late value, the submission in the making
static int invalidate_fails, locks, shared, counted[COUNTERS];
static void lock(void) { locks++; }
static void unlock(void) { locks--; }
static void plat_mutex_lock_shared(int *m) { (void)m; shared++; }
static void plat_mutex_unlock_shared(int *m) { (void)m; shared--; }
static void wb_cfg_init(void) {}
static void wb_note(const Tex *e, int kind) { (void)e; (void)kind; }
static void eager_sweep(uint64_t fence) { (void)fence; }
static void perf_count(int n) { counted[n]++; }
static uint64_t vk_sync_fence_done(void) { return finished; }
static uint64_t nvn_sync_ahead_guard(void) { return handed_over; }
static uint64_t vk_exec_recording_fence(void) { return recording; }
static int vk_exec_part_mark(void) { return 7; }
struct ctx { int vma; };
static struct ctx *vk_ctx(void) { static struct ctx c; return &c; }
static int vmaInvalidateAllocation(int vma, int a, int from, int size) { (void)vma; (void)a; (void)from; (void)size; return invalidate_fails; }

static int vk_mem_changed(uint64_t addr, uint64_t size, uint32_t since, uint32_t *now);
static int storage_rewritten(const Tex *e, uint32_t since, uint32_t *now) { return vk_mem_changed(e->pub.addr, e->t.L.size, since, now); }
static int storage_texels(const tex_t *t, const void *g, const void *r, uint8_t *staging, int write, int fast);
static void write_back_n(Tex **hit, int n);
static void vk_ahead_small(uint64_t addr, uint64_t fence);
'''

LIFE = r'''
// ---- the test's own account
typedef struct { int number; uint64_t value, frame; int whole, spoiled, drawn_over; } Picture;
//   whole: one piece in the map's own layout; spoiled: the game or a compute shader wrote the memory since
typedef struct {
    Tex e;
    Picture now, shot, before;   // the newest picture, the newest one copied, and that of the frame drawn before
    int in_memory;             // number of the picture the game reads; negative: its own writing
    uint64_t handed, noted;    // value of the newest picture handed out, and the frame that happened in
    int was_noted, neighbour, eager_ok;
    uint64_t second_writer;    // newest value whose compute shader wrote it
    uint32_t written;          // memory clock of the last change
    struct EagerSnap snap[2];
    EagerPart part[2][2];
    int staging[2];
    Tex other;                 // a second texture in the last bytes of the same memory
} Map;
enum { MAPS = 3 };
static Map map[MAPS];
static uint32_t memory_clock = 1;
static int next_picture, watching = 1, failures, told_small;
static long lagged, normal, dropped, asked_oneshot, waits;

static uint32_t word = 1;
static uint32_t roll(uint32_t n) { word ^= word << 13; word ^= word >> 17; word ^= word << 5; return word % n; }
static void wrong(const Map *m, const char *format, ...) {
    va_list a;
    va_start(a, format);
    fprintf(stderr, "frame %llu, map %d: ", (unsigned long long)gfx_counters.frames, m ? (int)(m - map) : -1);
    vfprintf(stderr, format, a);
    fputc('\n', stderr);
    va_end(a);
    if (++failures == 5) exit(1);
}
static Map *at(uint64_t addr) {
    for (int i = 0; i < MAPS; i++) if (map[i].e.pub.addr == addr) return &map[i];
    wrong(NULL, "memory at %llx belongs to no map", (unsigned long long)addr);
    exit(1);
}
static int vk_mem_changed(uint64_t addr, uint64_t size, uint32_t since, uint32_t *now) {
    Map *m = at(addr);
    if (size != m->e.t.L.size) wrong(m, "asks about %llu bytes", (unsigned long long)size);
    *now = memory_clock;
    return watching ? m->written > since : -1;
}
static void put(Map *m, int number) { m->in_memory = number; m->written = ++memory_clock; }
static int storage_texels(const tex_t *t, const void *g, const void *r, uint8_t *staging, int write, int fast) {
    (void)g; (void)r; (void)fast;
    Map *m = (Map *)((char *)t - offsetof(Tex, t));
    if (!write) wrong(m, "reads the game's memory into the picture");
    int number;
    memcpy(&number, staging, sizeof number);
    put(m, number);
    return 1;
}
static void write_back_n(Tex **hit, int n) {
    for (int i = 0; i < n; i++) {
        Map *m = (Map *)hit[i];
        if (i && hit[i - 1]->gpu_seq > hit[i]->gpu_seq) wrong(m, "goes back before an older picture");
        if (hit[i]->gpu_fence > finished) finished = hit[i]->gpu_fence;   // it waits for the GPU
        put(m, m->now.number);
        hit[i]->gpu_dirty = 0;
        hit[i]->wb_last = hit[i]->gpu_fence;
    }
}
static void vk_ahead_small(uint64_t addr, uint64_t fence) {
    Map *m = at(addr);
    if (fence != m->now.value) wrong(m, "the detector is told of value %llu", (unsigned long long)fence);
    told_small++;
}

static int is_grass(const Map *m) {
    return m->e.t.d.width == grass_cut_px && m->e.t.d.height == grass_cut_px && m->e.t.d.format == NVN_FORMAT_RGBA8 &&
           m->e.t.d.flags & NVN_TEXTURE_FLAGS_LINEAR_RENDER_TARGET;
}
// Which textures go back when the game waits: small ones, new ones, and the grass map at any size above the game's own.
static int goes_back(const Map *m) {
    return m->e.t.L.size <= wb_limit || m->e.run < WB_RUN || (grass_cut_px > 128 && is_grass(m));
}
static int recently(const Map *m) { return m->was_noted && m->noted + 16 >= gfx_counters.frames; }

static void draw(Map *m) {
    Tex *e = &m->e;
    uint64_t frame = gfx_counters.frames;
    int first = !e->run || e->run_frame != frame;
    if (first) {
        m->before = m->shot;
        e->run = e->run && e->run_frame + 1 == frame ? e->run < WB_RUN ? e->run + 1 : WB_RUN : 1;
        e->run_frame = frame;
    }
    // vk_texture_gpu_written
    e->gpu_dirty = 1;
    e->gpu_gen = memory_clock;
    static uint64_t order;
    e->gpu_seq = ++order;
    e->gpu_fence = recording;
    if (recording > e->wr_fence) e->wr_fence = recording;
    if (goes_back(m)) small_pending = 1;
    m->now = (Picture){.number = ++next_picture, .value = recording, .frame = frame, .whole = !!roll(12)};
    if (!roll(40)) return;   // a submission without commands of its own copies nothing
    first = !m->shot.number || m->shot.frame != frame;
    m->shot = m->now;
    struct EagerSnap *kept = e->previous, *used = e->eager;
    int kept_number = kept ? *(int *)kept->p->t.stg : 0;
    eager_rotate_grass(e);
    if (!first && (e->previous != kept || e->eager != used)) wrong(m, "a second submission of a frame changes the kept picture");
    if (e->previous && e->previous == e->eager) wrong(m, "both pictures share their memory");
    if (first && e->previous && e->previous != used && kept_number != *(int *)e->previous->p->t.stg) wrong(m, "lost the kept picture");
    if (!e->eager) e->eager = e->previous == &m->snap[0] ? &m->snap[1] : &m->snap[0];
    int k = e->eager == &m->snap[1], how = m->now.whole ? 0 : 1 + roll(5);
    m->staging[k] = m->now.number;
    for (int i = 0; i < 2; i++) {
        m->part[k][i] = (EagerPart){.g = {.row = 512, .wb = 512, .img = 4096, .nz = 1}, .t = {.slice = 4096, .stg = (uint8_t *)&m->staging[k]}};
    }
    EagerPart *p = &m->part[k][0];
    if (how == 2) p->t.ib = 1;        // converted by a shader
    if (how == 3) p->g.row = 640;     // the rows of the picture are longer
    if (how == 4) p->g.img = 8192;    // and so its slices
    if (how == 5) p->g.nz = 2;        // two of them
    *e->eager = (struct EagerSnap){.value = recording, .frame = frame, .gen = e->gpu_gen, .levels = 1, .layers = 1,
                                   .np = how == 1 ? 2 : 1, .p = p};
}
static void compute_writes(Map *m) {
    vk_texture_storage_bound_locked(&m->e.pub);
    if (m->before.number == m->shot.number) m->before.drawn_over |= recording > m->shot.value;
    if (recording > m->shot.value) m->shot.drawn_over = 1;   // in the value of the picture itself its copy comes last
    if (recording > m->second_writer) m->second_writer = recording;
}
static void game_writes(Map *m) {
    put(m, -++next_picture);
    m->now.spoiled = m->shot.spoiled = m->before.spoiled = 1;
}

// What the game's memory has to hold after a wait for `fence`, and what is still to come.
static void wait_for_gpu(uint64_t fence) {
    int expect[MAPS], count = 0, later = 0, after_dirty[MAPS];
    waits++;
    for (int i = 0; i < MAPS; i++) {
        Map *m = &map[i];
        expect[i] = m->in_memory;
        after_dirty[i] = m->e.gpu_dirty;
        if (!m->e.gpu_dirty || !goes_back(m)) continue;
        if (m->now.value <= fence) {
            after_dirty[i] = 0;
            if (m->now.spoiled && watching) { dropped++; continue; }   // the game wrote after the draw: its bytes stay
            expect[i] = m->now.number;
            m->handed = m->now.value;
            if (vk_ahead_g.oneshot) m->noted = gfx_counters.frames, m->was_noted = 1;
            count++, normal++;
            continue;
        }
        later = 1;
        const Picture *p = &m->before;
        if (m->eager_ok && p->number && p->frame + 1 == m->now.frame && p->value <= fence && p->value <= finished &&
            p->value > m->handed && p->whole && !p->spoiled && !p->drawn_over && m->second_writer <= m->now.value &&
            m->now.value <= handed_over && m->shot.number == m->now.number && !m->neighbour && watching && !invalidate_fails) {
            expect[i] = p->number;
            m->handed = p->value;
            m->noted = gfx_counters.frames, m->was_noted = 1;
            count++, lagged++;
        }
    }
    counted[PERF_CNT_WB] = told_small = 0;
    uint64_t taken = grass_previous_taken;
    vk_texture_write_back_small(fence);
    for (int i = 0; i < MAPS; i++) {
        Map *m = &map[i];
        if (m->in_memory != expect[i])
            wrong(m, "after the wait for %llu memory holds picture %d instead of %d (newest %d of value %llu, before it %d of %llu)",
                  (unsigned long long)fence, m->in_memory, expect[i], m->now.number, (unsigned long long)m->now.value,
                  m->before.number, (unsigned long long)m->before.value);
        if (m->e.wb_last != m->handed) wrong(m, "notes value %llu as gone back, not %llu", (unsigned long long)m->e.wb_last, (unsigned long long)m->handed);
        if (m->e.gpu_dirty != after_dirty[i]) wrong(m, "is %s to go back", after_dirty[i] ? "no longer" : "still");
    }
    if (small_pending != later) wrong(NULL, "%s to come after the wait for %llu", later ? "nothing is" : "something is still", (unsigned long long)fence);
    if (counted[PERF_CNT_WB] != count) wrong(NULL, "counts %d write-backs of %d", counted[PERF_CNT_WB], count);
    if (vk_ahead_on && told_small != count - (int)(grass_previous_taken - taken)) wrong(NULL, "the detector heard of %d", told_small);
    if ((long)grass_previous_taken != lagged) wrong(NULL, "counts %llu kept pictures, not %ld", (unsigned long long)grass_previous_taken, lagged);
}
// The value a late wait still has to last for: a picture the game reads at once, because none came back lately.
static void ask_oneshot(uint64_t from, uint64_t to) {
    uint64_t want = 0;
    for (int i = 0; i < MAPS; i++) {
        const Map *m = &map[i];
        if (m->e.gpu_dirty && goes_back(m) && !recently(m) && m->now.value > from && m->now.value <= to && m->now.value > want)
            want = m->now.value;
    }
    uint64_t got = vk_texture_oneshot(from, to);
    if (got != want) wrong(NULL, "a wait from %llu to %llu has to last until %llu, not %llu", (unsigned long long)from,
                           (unsigned long long)to, (unsigned long long)want, (unsigned long long)got);
    asked_oneshot += want != 0;
}

static void world(int side, int eager, int lag, int oneshot, int frames) {
    memset(map, 0, sizeof map);
    memset(oneoff_last, 0, sizeof oneoff_last);
    small_pending = 0;
    grass_cut_px = side;
    wb_eager = eager, wb_grass_lag = lag, vk_ahead_g.oneshot = oneshot;
    finished = handed_over = recording;
    max_owned = 0;
    for (int i = 0; i < MAPS; i++) {
        Map *m = &map[i];
        m->e.pub.addr = 0x10000000ull + 0x1000000ull * i;
        uint32_t s = i == 1 && roll(2) ? side / 2 : side;
        m->e.t.d.width = s, m->e.t.d.height = i == 2 && !roll(3) ? s * 2 : s;
        m->e.t.d.format = i == 2 && !roll(3) ? 9 : NVN_FORMAT_RGBA8;
        m->e.t.d.flags = i == 2 && !roll(2) ? 1 : NVN_TEXTURE_FLAGS_LINEAR_RENDER_TARGET | roll(4);
        m->e.t.L.size = (uint64_t)m->e.t.d.width * m->e.t.d.height * 4;
        m->eager_ok = is_grass(m) && eager == EAGER_ON && lag && oneshot;
        if (m->e.t.L.size > max_owned) max_owned = m->e.t.L.size;
    }
    int smooth = roll(2);   // a world as in the game, or one where everything happens
    for (int f = 0; f < frames; f++) {
        uint32_t odds = smooth ? 60 : 9;
        gfx_counters.frames += roll(150) ? 1 : 2 + roll(30);
        nowned = 0;
        for (int i = 0; i < MAPS; i++) {   // by address
            Map *m = &map[i];
            m->neighbour = !roll(odds) ? 1 + roll(2) : 0;
            m->other = (Tex){.pub.addr = m->e.pub.addr + (m->neighbour == 2 ? m->e.t.L.size - 256 : -4096),
                             .t.L.size = m->neighbour == 2 ? 512 : 4097};
            if (!roll(3) && !m->neighbour) m->other.t.L.size = 4096, m->neighbour = 3;   // ends where the map begins
            if (m->neighbour & 1) owned[nowned++] = &m->other;
            owned[nowned++] = &m->e;
            if (m->neighbour == 2) owned[nowned++] = &m->other;
            if (m->neighbour == 3) m->neighbour = 0;
        }
        for (int part = 0, parts = 1 + !roll(3); part < parts; part++) {
            recording++;
            for (int k = 0; k < MAPS; k++) {
                Map *m = &map[(k + f) % MAPS];
                if (m->now.number && !roll(odds)) compute_writes(m);
                if (!part ? roll(smooth ? 200 : 25) : !roll(2)) draw(m);
                if (m->now.number && m->e.gpu_dirty && !roll(odds)) compute_writes(m);
            }
            if (!roll(odds)) game_writes(&map[roll(MAPS)]);
        }
        if (!roll(odds)) { recording++; for (int i = 0; i < MAPS; i++) if (map[i].now.number && !roll(2)) compute_writes(&map[i]); }
        handed_over = roll(odds) ? recording : recording - roll(2);
        watching = !!roll(odds), invalidate_fails = !roll(odds) ? -1 : 0, vk_ahead_on = roll(2);
        for (int k = 0, n = 1 + roll(2); k < n; k++) {
            if (finished < recording) finished += roll((uint32_t)(recording - finished) + 1);
            if (smooth && recording - finished > 2) finished = recording - 1 - roll(2);
            ask_oneshot(finished, finished + roll(4));
            wait_for_gpu(finished + (roll(6) ? 0 : roll(3)) - (roll(6) ? 0 : roll(2)));
            if (!roll(odds)) game_writes(&map[roll(MAPS)]);
        }
    }
    if (locks || shared) wrong(NULL, "a lock is left (%d, %d)", locks, shared);
}

int main(int argc, char **argv) {
    word = (uint32_t)atoi(argv[1]) * 2654435761u + 1;
    (void)argc;
    recording = 10;
    static const int sides[] = {128, 64, 192, 256, 1024};
    for (int round = 0; round < 400; round++) {
        int off = roll(5);   // four worlds of five with everything on
        world(sides[round % 5], off ? EAGER_ON : (int)roll(3), off || roll(2), off || roll(2), 150);
    }
    if (!lagged || !normal || !dropped || !asked_oneshot) wrong(NULL, "some case never came up");
    printf("seed %s: %ld waits, %ld pictures of the frame before, %ld newest ones, %ld given up for the game's bytes, "
           "%ld waits for a single picture\n", argv[1], waits, lagged, normal, dropped, asked_oneshot);
    return failures != 0;
}
'''

PARTS = ['struct EagerSnap {', 'static int owned_lower(', 'static int grass_cut_map(', 'static int wb_wanted(',
         'static void eager_rotate_grass(', 'void vk_texture_storage_bound_locked(', '#define ONEOFF_N ',
         '#define ONEOFF_FRAMES ', 'static struct { uint64_t addr, frame; } oneoff_last[', 'static int oneoff_streaming(',
         'uint64_t vk_texture_oneshot(', 'static void write_previous_grass(', 'void vk_texture_write_back_small(']


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--cc')
    ap.add_argument('--seeds', type=int, default=8, help='runs with other random numbers (default 8)')
    a = ap.parse_args()
    if a.cc:
        os.environ['CC'] = a.cc
    with scratch('grass') as folder:
        exe = build(folder, 'grass', [], WORLD + cut('vk_texture.c', *PARTS) + LIFE, flags=['-O2'])
        runs = [subprocess.Popen([str(exe), str(seed)]) for seed in range(1, a.seeds + 1)]
        bad = sum(run.wait() != 0 for run in runs)
    print(f'grass write-back: {a.seeds - bad} of {a.seeds} runs right')
    sys.exit(bad != 0)


if __name__ == '__main__':
    main()
