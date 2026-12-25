// What a game that runs a frame ahead does to the GPU's reads, and reads too soon itself (vk_ahead.h).
//
// Every use that the GPU makes of the game's memory after the recording is noted with its submission. When the frame wait
// for submission A returns, a late wait would only have covered L. The memory that the submissions after L up to A use is
// copied aside then, and at the start of the next frame wait, when the late game would have waited for A, compared: what
// is different the game has written under the GPU's hands.
//
// The other way round: what those submissions write, the game would not have found yet.
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "platform/platform.h"
#include "vk.h"
#include "vk_ahead.h"
#include "vk_exec.h"

#define KIB(x) ((double)(x) / 1024.0)
#define U(x) ((unsigned long long)(x))
enum { NOTES_MOST = 1 << 18, KNOWN_FOR = 64, ONCE_IN = 16 };    // KNOWN_FOR submissions, ONCE_IN frames
#define COPY_MOST (32ull << 20)

typedef struct { uint64_t lo, hi, value; int use; } Note;
typedef struct { Note *n; int count, room; } Notes;
static PlatMutex lock = PLAT_MUTEX_INIT;
static Notes uses, writes;              // use of a write: AHW_*
static uint64_t forgotten;              // notes for which there was no room

static uint64_t frame, asked, late, from, to;   // (from, to]: what the last frame wait would have left open
static int giving;                      // the results of the wait's submissions are being given to the game
static struct { uint64_t addr, size, value; } known[64];        // what the game read lately
static struct { uint64_t addr, frame; } targets[64];

// Memory with the same uses, a bit each.
typedef struct { uint64_t lo, hi, copy; uint32_t uses; } Piece;     // copy: where its bytes are; UINT64_MAX: nowhere
static Piece *pieces;                   // from here on the game's thread only
static int npieces, rpieces, armed;
static uint8_t *copies;
#define RACING ((1u << AH_BOUND) - 1)

typedef struct { uint64_t read, changed, frames, most; } Use;
enum { ANY = AH_N, IN_USE, LINES };     // all together; what is copied into mirrors and used from there
typedef struct {
    Use use[LINES];
    uint64_t waits, late, behind, uncopied, ns;
    uint64_t reads, early, early_new, early_bytes, small, small_early, small_new, results[AHW_N];
} Sums;
static Sums now, whole;                 // since the last line, and the run. lock
static uint64_t line_ns;

typedef struct { uint64_t lo, size, first, bytes, frames, last; uint32_t flags; int use, mirrored; } Pool;
static Pool pools[32];
static int npools;

static const char *const names[LINES] = {"vb", "ib", "ubo", "ssbo", "ind", "copy", "msync", "deswz", "wb", "wbm", "bound", "all", "msync&bound"};

void vk_ahead_check_start(void) {
    copies = malloc(COPY_MOST);
    if (!copies) rt_fatal("vk: out of memory for the sync-ahead check");
    rt_log("sync-ahead check: %s", vk_ahead_g.lag ? "beside the late frame wait: what the game changes under the GPU's hands in spite of the measures"
           : vk_mem_shadow_on() ? "the frame wait stays exact; there is shadow storage, so this only tells roughly what a late one would run into"
                                : "the frame wait stays exact; what a late one would run into");
}

// ---- notes
static uint64_t value_of(uint64_t value) {
    if (!value) value = vk_exec_recording_fence();
    return value ? value : vk_sync_issued() + 1;
}

static void note(Notes *l, Note n) {    // lock
    Note *last = l->count ? &l->n[l->count - 1] : NULL;
    if (last && last->use == n.use && last->value == n.value && n.lo <= last->hi && n.hi >= last->lo) {
        if (n.lo < last->lo) last->lo = n.lo;
        if (n.hi > last->hi) last->hi = n.hi;
        return;
    }
    if (l->count == NOTES_MOST) { forgotten++; return; }
    if (l->count == l->room) {
        l->n = realloc(l->n, sizeof *l->n * (size_t)(l->room = l->room ? l->room * 2 : 1024));
        if (!l->n) rt_fatal("vk: out of memory for the sync-ahead check");
    }
    l->n[l->count++] = n;
}

void vk_ahead_read(uint64_t addr, uint64_t size, int use, uint64_t value) {
    // Draw after draw binds the same: a thread remembers what it noted
    static _Thread_local Note mine[1024];
    Note n = {addr, addr + size, 0, use};
    if (!vk_ahead_on || !size || n.hi < addr || use < 0 || use >= AH_N) return;
    n.value = value_of(value);
    Note *m = &mine[(addr * 0x9e3779b97f4a7c15ull ^ (size + (uint64_t)use) * 0xbf58476d1ce4e5b9ull) >> 54];
    if (m->lo == n.lo && m->hi == n.hi && m->value == n.value && m->use == use) return;
    *m = n;
    plat_mutex_lock(&lock);
    note(&uses, n);
    plat_mutex_unlock(&lock);
}

void vk_ahead_span(const VkMemSpan *sp, uint64_t addr, uint64_t size, int use) {
    static const int as[VK_MUSE_N] = {[VK_MUSE_VB] = AH_VB, [VK_MUSE_IB] = AH_IB, [VK_MUSE_UBO] = AH_UBO, [VK_MUSE_SSBO] = AH_SSBO, [VK_MUSE_IND] = AH_IND,
                                      [VK_MUSE_COPY_SRC] = AH_COPY, [VK_MUSE_GPU_WRITE] = AH_WB, [VK_MUSE_CPU_READ] = AH_SSBO};
    int where = vk_mem_span_inplace(sp);
    if (where == 1) vk_ahead_read(addr, size, as[use], 0);
    else if (where == 2 && use != VK_MUSE_GPU_WRITE) vk_ahead_read(addr, size, AH_BOUND, 0);      // vk_wback.c notes those
}

void vk_ahead_gpu_write(uint64_t addr, uint64_t size, int kind, uint64_t value) {
    if (!vk_ahead_on || !size) return;
    value = value_of(value);
    plat_mutex_lock(&lock);
    note(&writes, (Note){addr, addr + size, value, kind});
    plat_mutex_unlock(&lock);
}

// ---- what the game reads
void vk_ahead_invalidate(uint64_t addr, uint64_t size) {
    if (!vk_ahead_on || !size) return;
    uint64_t newest = vk_sync_issued(), early = 0;
    uint64_t over = vk_ahead_g.lag ? vk_sync_fence_done() : 0;          // really late, and waited for by now: all is well
    plat_mutex_lock(&lock);
    for (int i = 0; i < writes.count; i++) {
        const Note *w = &writes.n[i];           // all after `from`
        if (w->value > to || w->value <= over || w->lo >= addr + size || w->hi <= addr) continue;
        early += (w->hi < addr + size ? w->hi : addr + size) - (w->lo > addr ? w->lo : addr);
    }
    int at = 0, is_new = 1;
    for (int i = 0; i < 64; i++) {
        if (known[i].addr == addr && known[i].size == size) { at = i, is_new = known[i].value + KNOWN_FOR < newest; break; }
        if (known[i].value < known[at].value) at = i;
    }
    known[at].addr = addr, known[at].size = size, known[at].value = newest;
    now.reads++;
    if (early) now.early++, now.early_bytes += early, now.early_new += (uint64_t)is_new;
    plat_mutex_unlock(&lock);
}

void vk_ahead_small(uint64_t addr, uint64_t value) {
    if (!vk_ahead_on) return;
    plat_mutex_lock(&lock);
    if (giving) {
        int at = 0, is_new = 1;
        for (int i = 0; i < 64; i++) {
            if (targets[i].addr == addr) { at = i, is_new = targets[i].frame + ONCE_IN < frame; break; }
            if (targets[i].frame < targets[at].frame) at = i;
        }
        targets[at].addr = addr, targets[at].frame = frame;
        now.small++;
        if (value > late) now.small_early++, now.small_new += (uint64_t)is_new;
    }
    plat_mutex_unlock(&lock);
}

// ---- what the game writes
static int by_start(const void *x, const void *y) {
    const Note *a = x, *b = y;
    return a->lo < b->lo ? -1 : a->lo > b->lo;
}

// Cuts the notes, in order of their start, at every start and end of one: pieces that do not overlap, each with all its uses.
static void cut(const Note *n, int count) {
    uint64_t end[AH_N] = {0}, at = 0;   // how far each use goes from here
    npieces = 0;
    for (int i = 0; i < count || at != UINT64_MAX;) {
        uint32_t in = 0;
        uint64_t next = i < count ? n[i].lo : UINT64_MAX;
        for (int u = 0; u < AH_N; u++) if (end[u] > at) in |= 1u << u, next = end[u] < next ? end[u] : next;
        if (in && next > at) {
            if (npieces == rpieces) {
                pieces = realloc(pieces, sizeof *pieces * (size_t)(rpieces = rpieces ? rpieces * 2 : 1024));
                if (!pieces) rt_fatal("vk: out of memory for the sync-ahead check");
            }
            pieces[npieces++] = (Piece){at, next, UINT64_MAX, in};
        }
        at = next;
        for (; i < count && n[i].lo == at; i++) if (n[i].hi > end[n[i].use]) end[n[i].use] = n[i].hi;
    }
}

// The game may have given it back by now.
static int readable(uint64_t lo, uint64_t hi) {
    for (uint64_t end; lo < hi; lo = end) {
        int is = plat_mem_state(lo, hi, &end);
        if ((is != PLAT_PROT_READ && is != PLAT_PROT_RW) || end <= lo) return 0;
    }
    return 1;
}

static uint64_t bytes_changed(const Piece *p) {
    const uint8_t *is = (const uint8_t *)(uintptr_t)p->lo, *was = copies + p->copy;
    uint64_t size = p->hi - p->lo, n = 0;
    if (!memcmp(is, was, size)) return 0;
    for (uint64_t i = 0; i < size; i++) n += is[i] != was[i];
    return n;
}

static void copy_all(void) {
    uint64_t used = 0;
    for (int i = 0; i < npieces; i++) {
        Piece *p = &pieces[i];
        uint64_t size = p->hi - p->lo;
        for (int u = 0; u < AH_N; u++) if (p->uses >> u & 1) now.use[u].read += size;
        if (p->uses >> AH_MSYNC & p->uses >> AH_BOUND & 1) now.use[IN_USE].read += size;
        if (!(p->uses & RACING)) continue;
        now.use[ANY].read += size;
        if (used + size > COPY_MOST || !readable(p->lo, p->hi)) { now.uncopied += size; continue; }
        memcpy(copies + used, (const void *)(uintptr_t)p->lo, size);
        p->copy = used, used += size;
    }
}

static void of_pool(int use, uint64_t addr, uint64_t bytes) {
    Pool is = {.use = use};
    vk_mem_pool_info(addr, &is.lo, &is.size, &is.flags, &is.mirrored);
    int i = 0, least = 0;
    for (; i < npools && (pools[i].use != use || pools[i].lo != is.lo); i++) if (pools[i].bytes < pools[least].bytes) least = i;
    if (i == npools) {
        if (npools < 32) npools++; else i = least;
        is.first = addr - is.lo, pools[i] = is;
    }
    pools[i].bytes += bytes;
    if (pools[i].last != frame) pools[i].last = frame, pools[i].frames++;
}

void vk_ahead_frame_entry(void) {
    if (!vk_ahead_on || !armed) return;
    uint64_t t0 = plat_now_ns(), sum[LINES] = {0};
    for (int i = 0; i < npieces; i++) {
        const Piece *p = &pieces[i];
        uint64_t n = p->copy != UINT64_MAX && readable(p->lo, p->hi) ? bytes_changed(p) : 0;
        if (!n) continue;
        sum[ANY] += n;
        if (p->uses >> AH_MSYNC & p->uses >> AH_BOUND & 1) sum[IN_USE] += n;
        for (int u = 0; u < AH_BOUND; u++) if (p->uses >> u & 1) sum[u] += n, of_pool(u, p->lo, n);
    }
    armed = 0;
    plat_mutex_lock(&lock);
    for (int u = 0; u < LINES; u++) {
        now.use[u].changed += sum[u], now.use[u].frames += sum[u] > 0;
        if (sum[u] > now.use[u].most) now.use[u].most = sum[u];
    }
    now.ns += plat_now_ns() - t0;
    plat_mutex_unlock(&lock);
}

void vk_ahead_frame_lag(uint64_t a, uint64_t l, int behind) {
    if (!vk_ahead_on) return;
    plat_mutex_lock(&lock);
    frame++, asked = a, late = l, giving = 1;
    now.behind += behind && l < a;
    plat_mutex_unlock(&lock);
}

// ---- the log
static void add(Sums *to, const Sums *s) {
    for (size_t i = 0; i < sizeof *s / 8; i++) {
        size_t in_use = i % (sizeof(Use) / 8);
        uint64_t *a = (uint64_t *)to + i, b = ((const uint64_t *)s)[i];
        if (i < sizeof s->use / 8 && in_use == offsetof(Use, most) / 8) *a = b > *a ? b : *a;
        else *a += b;
    }
}

static void log_line(const Sums *s, const char *what) {
    double f = s->waits ? (double)s->waits : 1;
    char text[1024] = "";
    int at = 0;
    for (int u = 0; u < LINES; u++) {
        const Use *x = &s->use[u];
        if (x->read) at += snprintf(text + at, sizeof text - (size_t)at, " %s %.1f of %.1f (in %llu, most %.1f)", names[u], KIB(x->changed) / f, KIB(x->read) / f, U(x->frames), KIB(x->most));
        if (at > 900) break;
    }
    rt_log("sync-ahead check: %s %llu frames, %llu of them late, the GPU behind in %llu: KiB a frame changed after the wait, of those the GPU reads (in so many "
           "frames):%s; not compared %.1f KiB; notes lost %llu; %.3f ms a frame", what, U(s->waits), U(s->late), U(s->behind), text[0] ? text : " none",
           KIB(s->uncopied) / f, U(forgotten), (double)s->ns / f / 1e6);
    rt_log("sync-ahead check: %s results the game reads too soon: %llu of %llu invalidated ranges (%llu not read lately, %.1f KiB), %llu of %llu small targets "
           "(%llu not read lately); not there yet: %llu writes, %llu counters, %llu samples, %llu events", what, U(s->early), U(s->reads), U(s->early_new),
           KIB(s->early_bytes), U(s->small_early), U(s->small), U(s->small_new), U(s->results[AHW_WRITE]), U(s->results[AHW_COUNTER]),
           U(s->results[AHW_SAMPLES]), U(s->results[AHW_EVENT]));
}

void vk_ahead_frame_done(int ok) {
    if (!vk_ahead_on) return;
    static Note *mine;                  // the notes of this wait's submissions
    static int room;
    uint64_t t0 = plat_now_ns();
    int count = 0, left = 0;
    plat_mutex_lock(&lock);
    giving = 0;
    if (!ok) { plat_mutex_unlock(&lock); return; }
    from = late, to = asked;
    if (room < uses.count) {
        room = uses.room;
        mine = realloc(mine, sizeof *mine * (size_t)room);
        if (!mine) rt_fatal("vk: out of memory for the sync-ahead check");
    }
    for (int i = 0; i < uses.count; i++) {
        if (uses.n[i].value > to) uses.n[left++] = uses.n[i];
        else if (uses.n[i].value > from) mine[count++] = uses.n[i];
    }
    uses.count = left, left = 0;
    for (int i = 0; i < writes.count; i++) {
        if (writes.n[i].value > from && writes.n[i].value <= to) now.results[writes.n[i].use]++;
        if (writes.n[i].value > from) writes.n[left++] = writes.n[i];
    }
    writes.count = left;
    now.waits++, now.late += from < to;
    plat_mutex_unlock(&lock);

    if (count) qsort(mine, (size_t)count, sizeof *mine, by_start);
    cut(mine, count);
    plat_mutex_lock(&lock);
    copy_all();
    armed = 1;
    uint64_t t = plat_now_ns();
    now.ns += t - t0;
    int told = line_ns && t - line_ns >= 1000000000ull;
    Sums s = now;
    if (told) add(&whole, &now), now = (Sums){0};
    if (told || !line_ns) line_ns = t;
    plat_mutex_unlock(&lock);
    if (told) log_line(&s, "1 s:");
}

static int by_bytes(const void *x, const void *y) {
    const Pool *a = x, *b = y;
    return a->bytes > b->bytes ? -1 : a->bytes < b->bytes;
}

void vk_ahead_log_final(void) {
    static int told;
    if (!vk_ahead_on || __atomic_exchange_n(&told, 1, __ATOMIC_ACQ_REL)) return;
    plat_mutex_lock(&lock);
    add(&whole, &now), now = (Sums){0};
    plat_mutex_unlock(&lock);
    log_line(&whole, "run:");
    qsort(pools, (size_t)npools, sizeof *pools, by_bytes);
    for (int i = 0; i < npools && i < 12; i++) {
        const Pool *p = &pools[i];
        rt_log("sync-ahead check: %s, pool %#llx (%.1f MiB, flags %#x, %s), first at +%#llx: %.1f KiB changed in %llu frames", names[p->use], U(p->lo),
               KIB(p->size) / 1024, p->flags, p->mirrored ? "mirrored" : "in place", U(p->first), KIB(p->bytes), U(p->frames));
    }
}
