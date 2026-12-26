// The frame ahead in place (runtime/vk_ahead.c, vk_ahead_check.c): which measures are on, what the frame wait still waits
// for, and whether the check counts what the game changes under the GPU's hands. Random notes from four threads, writes by
// the game, late and exact waits, against a model that remembers the uses of every single byte.
// clang <a runtime file's flags> tests/ahead_test.c runtime/vk_ahead.c runtime/vk_ahead_check.c <platform>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "cfg.h"
#include "host.h"
#include "platform/platform.h"
#include "vk.h"
#include "vk_ahead.h"
#include "vk_exec.h"

#define CHECK(x) do { if (!(x)) { printf("%s:%d: %s\n", __FILE__, __LINE__, #x); exit(1); } } while (0)
enum { ARENA = 48 << 10, RING = 8, FRAMES = 700, SLOTS = 40 };

static uint32_t seed = 12345;
static uint32_t rnd(uint32_t n) { seed ^= seed << 13, seed ^= seed >> 17, seed ^= seed << 5; return seed % n; }

// ---- what the modules call
static uint64_t issued, done, recording;
static const char *mode = "1", *off = "";
static int shadow, ahead = 1, inplace, logged;
static uint64_t shot;
static uint8_t *arena;
int vk_mirror_on;
const char *cfg_value(const char *name) { CHECK(!strcmp(name, "TOTK_SYNC_AHEAD")); return mode; }
int rt_knob(const char *name, const char *usual) { return strstr(off, name) ? usual[0] == '0' : usual[0] == '1'; }
int vk_mem_shadow_on(void) { return shadow; }
int nvn_sync_ahead_on(void) { return ahead; }
uint64_t vk_sync_fence_done(void) { return done; }
uint64_t vk_sync_issued(void) { return issued; }
uint64_t vk_exec_recording_fence(void) { return recording; }
uint64_t vk_texture_oneshot(uint64_t lo, uint64_t hi) { return shot > lo && shot <= hi ? shot : 0; }
void vk_mem_ahead_log(void) {}
int vk_mem_span_inplace(const VkMemSpan *sp) { (void)sp; return inplace; }
int vk_mem_pool_info(uint64_t addr, uint64_t *lo, uint64_t *size, uint32_t *flags, int *mirrored) {
    (void)addr;
    *lo = (uintptr_t)arena, *size = ARENA, *flags = 0, *mirrored = 0;
    return 1;
}
void rt_fatal(const char *fmt, ...) { printf("fatal: %s\n", fmt); exit(1); }

static char run_text[2][1200];
static uint64_t lost, early, reads, early_new, small_early, small_all, small_new, results[AHW_N];
static double uncopied, early_kib;
static struct { double kib; uint64_t frames; } of_pool[AH_N];
static const char *const names[] = {"vb", "ib", "ubo", "ssbo", "ind", "copy", "msync", "deswz", "wb", "wbm", "bound", "all", "msync&bound"};
void rt_log(const char *fmt, ...) {
    va_list a;
    va_start(a, fmt);
    logged++;
    if (strstr(fmt, "KiB a frame changed") && !strcmp(va_arg(a, const char *), "run:")) {
        va_end(a);
        va_start(a, fmt);
        vsnprintf(run_text[0], sizeof run_text[0], fmt, a);
        va_end(a);
        va_start(a, fmt);
        va_arg(a, const char *);
        for (int i = 0; i < 3; i++) va_arg(a, unsigned long long);
        va_arg(a, const char *);
        uncopied = va_arg(a, double), lost = va_arg(a, unsigned long long);
    } else if (strstr(fmt, "reads too soon") && !strcmp(va_arg(a, const char *), "run:")) {
        early = va_arg(a, unsigned long long), reads = va_arg(a, unsigned long long), early_new = va_arg(a, unsigned long long);
        early_kib = va_arg(a, double);
        small_early = va_arg(a, unsigned long long), small_all = va_arg(a, unsigned long long), small_new = va_arg(a, unsigned long long);
        for (int i = 0; i < AHW_N; i++) results[i] = va_arg(a, unsigned long long);
    } else if (strstr(fmt, "first at")) {
        const char *is = va_arg(a, const char *);
        int u = 0;
        while (strcmp(names[u], is)) u++;
        CHECK(u < AH_BOUND && !of_pool[u].frames);
        va_arg(a, unsigned long long), va_arg(a, double), va_arg(a, unsigned), va_arg(a, const char *), va_arg(a, unsigned long long);
        of_pool[u].kib = va_arg(a, double), of_pool[u].frames = va_arg(a, unsigned long long);
    }
    va_end(a);
}

// ---- the measures and the wait
static void measures(void) {
    static const char *const each[] = {"SYNC_AHEAD_MSYNC", "SYNC_AHEAD_WBMERGE", "SYNC_AHEAD_DESWZ", "SYNC_AHEAD_READS", "SYNC_AHEAD_ONESHOT",
                                       "SYNC_AHEAD_QUERIES", "SYNC_AHEAD_PARTS", "SYNC_AHEAD_MASK"};
    for (int i = -1; i < 8; i++) {
        off = i < 0 ? "" : each[i];
        vk_ahead_init();
        const int *is = &vk_ahead_g.msync;
        CHECK(vk_ahead_g.lag == 1 && !vk_ahead_on);
        for (int k = 0; k < 8; k++) CHECK(is[k] == ((k == 5) == (k == i)));
    }
    off = "", shadow = 1, vk_ahead_init();
    CHECK(!vk_ahead_g.lag && !vk_ahead_g.msync && !vk_ahead_g.mask && !vk_ahead_on);
    shot = 5;
    CHECK(!vk_ahead_oneshot(1, 9));                 // the wait is exact anyway
    shadow = 0, ahead = 0, vk_ahead_init();
    CHECK(!vk_ahead_g.lag && !vk_ahead_g.reads);

    ahead = 1, off = "SYNC_AHEAD_QUERIES", vk_ahead_init();
    uint64_t newest = 0;
    for (int i = 0; i < 20000; i++) {
        uint64_t sure = newest + rnd(6), asked = sure + rnd(6), want = 0;
        sure = sure > 3 ? sure - 3 : 0;
        if (!rnd(2)) { uint64_t v = newest + rnd(4); vk_ahead_query(v); if (v > newest) newest = v; if (v > 2) vk_ahead_query(v - 2); }
        shot = newest + rnd(8), shot = shot > 4 ? shot - 4 : 0, done = newest + rnd(3), done = done ? done - 1 : 0;
        if (newest > sure && newest <= asked && newest > done) want = newest;
        if (shot > sure && shot <= asked && shot > want) want = shot;
        CHECK(vk_ahead_oneshot(sure, asked) == want);
    }
    off = "SYNC_AHEAD_ONESHOT", vk_ahead_init();
    shot = 5, done = 0;
    CHECK(!vk_ahead_oneshot(1, 9));
    done = 0, shot = 0;
}

// ---- the check
typedef struct { uint64_t addr, size, value; int use; } Job;
static Job jobs[4][64];
static int njobs[4];
static pthread_barrier_t go, over;
static int stop;
static uint8_t used[RING][AH_N][ARENA];             // by submission
static uint64_t used_by[RING];
static uint8_t copy[ARENA], *closed, *huge;
static uint16_t in[ARENA];
static uint64_t from, to;                          // what the last wait left open
static uint64_t huge_by, closed_by, frames, model_late, model_behind;
static uint64_t is_read[13], is_changed[13], is_most[13], is_frames[13];
static double is_uncopied;

static void *notes_of(void *arg) {
    int t = (int)(intptr_t)arg;
    for (;;) {
        pthread_barrier_wait(&go);
        if (stop) return NULL;
        for (int twice = 0; twice < 2; twice++)
            for (int i = 0; i < njobs[t]; i++) vk_ahead_read(jobs[t][i].addr, jobs[t][i].size, jobs[t][i].use, jobs[t][i].value);
        pthread_barrier_wait(&over);
    }
}

static uint8_t *uses_of(uint64_t value, int use) {
    int r = (int)(value % RING);
    if (used_by[r] != value) memset(used[r], 0, sizeof used[r]), used_by[r] = value;
    return used[r][use];
}

static void make_notes(void) {
    recording = rnd(3) ? issued + 1 + rnd(2) : 0;
    uint64_t now = issued + 1, unsaid = recording ? recording : now;
    for (int t = 0; t < 4; t++) {
        njobs[t] = 0;
        for (int i = (int)rnd(12); i > 0; i--) {
            Job j = {.size = 1 + rnd(rnd(4) ? 600 : 9000), .use = (int)rnd(AH_N), .value = rnd(3) ? 0 : now + rnd(2)};
            uint64_t at = rnd(ARENA);
            const Job *was = njobs[t] ? &jobs[t][njobs[t] - 1] : NULL;
            if (was && rnd(2)) {                            // close to the last, or the same with one thing changed
                j.value = rnd(3) ? was->value : now + rnd(2), at = was->addr - (uintptr_t)arena;
                if (rnd(3)) j.use = was->use, at += was->size + rnd(60), at = at > 30 ? at - 30 : 0;
                else if (rnd(2)) j.size = was->size;
                if (at >= ARENA) at = ARENA - 1;
            }
            if (at + j.size > ARENA) j.size = ARENA - at;
            j.addr = (uintptr_t)arena + at;
            memset(uses_of(j.value ? j.value : unsaid, j.use) + at, 1, j.size);
            jobs[t][njobs[t]++] = j;
        }
    }
    // One range with every use, and one start with many sizes: they must not hide each other
    for (int k = 0, at = (int)rnd(ARENA - 3000), by_use = (int)rnd(2); k < 40; k++) {
        Job j = {(uintptr_t)arena + (uint64_t)at, by_use ? 90 : 1 + rnd(3000), now, by_use ? k % AH_N : AH_IND};
        memset(uses_of(now, j.use) + at, 1, j.size);
        jobs[3][njobs[3]++] = j;
    }
    if (huge_by <= from && !rnd(20)) huge_by = now, jobs[0][njobs[0]++] = (Job){(uintptr_t)huge, 40 << 20, now, AH_VB};
    if (closed_by <= from && !rnd(9)) closed_by = now, jobs[1][njobs[1]++] = (Job){(uintptr_t)closed, 8192, now, AH_IB};
    pthread_barrier_wait(&go);
    pthread_barrier_wait(&over);
    vk_ahead_read((uintptr_t)arena, 0, AH_VB, now);
}

static struct { uint64_t value; int kind; } slot[SLOTS];
static uint64_t read_at[SLOTS], drawn_at[SLOTS];
static uint64_t m_reads, m_early, m_new, m_bytes, m_small, m_small_early, m_small_new, m_results[AHW_N];
static uint64_t place(int s) { return 0x100000 + (uint64_t)s * 256; }

static void check(void) {
    mode = "1", off = "SYNC_AHEAD_CHECK";
    vk_ahead_init();
    CHECK(vk_ahead_on && vk_ahead_g.lag && vk_ahead_g.msync);
    mode = "check", off = "";
    vk_ahead_init();
    CHECK(vk_ahead_on && !vk_ahead_g.lag && !vk_ahead_g.msync);
    pthread_t threads[4];
    pthread_barrier_init(&go, NULL, 5), pthread_barrier_init(&over, NULL, 5);
    for (int t = 0; t < 4; t++) pthread_create(&threads[t], NULL, notes_of, (void *)(intptr_t)t);
    // As the game's memory is made: elsewhere Linux says of no page that it is there
    arena = (uint8_t *)(uintptr_t)(3ull << 36), huge = (uint8_t *)(uintptr_t)(5ull << 36);
    CHECK(plat_mem_reserve((uintptr_t)arena, ARENA, 0) && plat_mem_commit((uintptr_t)arena, ARENA));
    CHECK(plat_mem_reserve((uintptr_t)huge, 40 << 20, 0) && plat_mem_commit((uintptr_t)huge, 40 << 20));
    closed = (uint8_t *)(uintptr_t)(1ull << 37);
    CHECK(plat_mem_reserve((uintptr_t)closed, 1 << 20, 0) && plat_mem_commit((uintptr_t)closed, 4096));       // the first page only
    for (int i = 0; i < ARENA; i++) arena[i] = (uint8_t)rnd(256);
    issued = 1;
    int armed = 0;
    for (uint64_t f = 1; f <= FRAMES; f++) {
        for (int s = (int)rnd(4); s > 0; s--) {
            make_notes();
            for (int k = (int)rnd(5); k > 0; k--) {
                int at = (int)rnd(SLOTS), kind = (int)rnd(AHW_N);
                if (slot[at].value > from) continue;    // still counted
                int said = rnd(2) || !recording;
                slot[at].value = said ? issued + 1 : recording, slot[at].kind = kind;
                vk_ahead_gpu_write(place(at), 100, kind, said ? issued + 1 : 0);
            }
            issued++;
        }
        vk_ahead_g.lag = f > FRAMES / 2;
        if (f % 250 == 0) nanosleep(&(struct timespec){1, 50000000}, NULL);      // a line a second, and the sums go on
        // The game reads
        for (int k = (int)rnd(6); k > 0; k--) {
            int at = (int)rnd(f % 100 < 50 ? 6 : SLOTS);
            if (!rnd(3)) for (int s = 0; s < SLOTS; s++) if (slot[s].value > from && slot[s].value <= to) at = s;
            int whole = place(at) % 512 == 0;
            uint64_t bytes = 0, lo = place(at) + (whole ? 0 : 50), size = whole ? 256 : 20;
            done = to > 0 ? to - rnd(2) : 0;
            if (slot[at].value > from && slot[at].value <= to && !(vk_ahead_g.lag && slot[at].value <= done)) bytes = whole ? 100 : 20;
            vk_ahead_invalidate(lo, size);
            m_reads++, m_bytes += bytes, m_early += bytes > 0;
            m_new += bytes > 0 && (!read_at[at] || read_at[at] + 64 < issued);
            read_at[at] = issued;
        }
        // and writes, some of it with what is there already
        for (int k = (int)rnd(8); k > 0; k--) {
            int at = (int)rnd(ARENA), n = 1 + (int)rnd(4000), same = !rnd(3);
            for (int i = at; i < at + n && i < ARENA; i++) if (!same) arena[i] = (uint8_t)rnd(256);
        }
        vk_ahead_frame_entry();
        if (armed) {
            uint64_t sum[13] = {0};
            for (int i = 0; i < ARENA; i++) {
                if (copy[i] == arena[i] || !(in[i] & ((1 << AH_BOUND) - 1))) continue;
                for (int u = 0; u < AH_BOUND; u++) sum[u] += in[i] >> u & 1;
                sum[11]++, sum[12] += (in[i] >> AH_MSYNC & 1) && (in[i] >> AH_BOUND & 1);
            }
            for (int u = 0; u < 13; u++) is_changed[u] += sum[u], is_frames[u] += sum[u] > 0, is_most[u] = sum[u] > is_most[u] ? sum[u] : is_most[u];
            armed = 0;
        }
        // The frame wait
        uint64_t asked = issued > 2 ? issued - rnd(2) : issued, late = asked - (asked > to ? rnd((uint32_t)(asked - to) + 1) : 0);
        if (asked < to) asked = late = to;
        int behind = (int)rnd(2), ok = rnd(12) > 0;
        vk_ahead_frame_lag(asked, late, behind);
        model_behind += behind && late < asked;
        for (int k = (int)rnd(4); k > 0; k--) {
            int at = (int)rnd(f % 100 < 50 ? 5 : SLOTS);
            for (int s = 0, rare = !rnd(3); rare && s < SLOTS; s++) if (drawn_at[s] && drawn_at[s] + 16 + rnd(2) == f) at = s;
            uint64_t by = late + rnd(3) - (late > 0);
            vk_ahead_small(place(at), by);
            m_small++;
            if (by > late) m_small_early++, m_small_new += !drawn_at[at] || drawn_at[at] + 16 < f;
            drawn_at[at] = f;
        }
        vk_ahead_frame_done(ok);
        vk_ahead_small(place(0), asked + 1);        // not in a wait: does not count
        if (!ok) continue;
        from = late, to = asked, frames++, model_late += from < to, armed = 1;
        memset(in, 0, sizeof in);
        for (uint64_t v = from + 1; v <= to; v++) {
            if (used_by[v % RING] != v) continue;
            for (int u = 0; u < AH_N; u++) for (int i = 0; i < ARENA; i++) in[i] |= (uint16_t)(used[v % RING][u][i] << u);
        }
        for (int i = 0; i < ARENA; i++) {
            for (int u = 0; u < AH_N; u++) is_read[u] += in[i] >> u & 1;
            is_read[11] += (in[i] & ((1 << AH_BOUND) - 1)) != 0, is_read[12] += (in[i] >> AH_MSYNC & 1) && (in[i] >> AH_BOUND & 1);
        }
        if (huge_by > from && huge_by <= to) is_read[AH_VB] += 40 << 20, is_read[11] += 40 << 20, is_uncopied += 40 << 20;
        if (closed_by > from && closed_by <= to) is_read[AH_IB] += 8192, is_read[11] += 8192, is_uncopied += 8192;
        for (int s = 0; s < SLOTS; s++) if (slot[s].value > from && slot[s].value <= to) m_results[slot[s].kind]++;
        memcpy(copy, arena, ARENA);
    }
    stop = 1, pthread_barrier_wait(&go);
    for (int t = 0; t < 4; t++) pthread_join(threads[t], NULL);

    vk_ahead_log_final();
    int told = logged;
    vk_ahead_log_final();
    CHECK(logged == told);                          // once
    char want[1200];
    int at = snprintf(want, sizeof want, "sync-ahead check: run: %llu frames, %llu of them late, the GPU behind in %llu: KiB a frame changed after the wait, of those "
                      "the GPU reads (in so many frames):", (unsigned long long)frames, (unsigned long long)model_late, (unsigned long long)model_behind);
    for (int u = 0; u < 13; u++)
        at += snprintf(want + at, sizeof want - (size_t)at, " %s %.1f of %.1f (in %llu, most %.1f)", names[u], (double)is_changed[u] / 1024 / (double)frames,
                       (double)is_read[u] / 1024 / (double)frames, (unsigned long long)is_frames[u], (double)is_most[u] / 1024);
    if (strncmp(want, run_text[0], (size_t)at)) { printf("want %s\nis   %s\n", want, run_text[0]); exit(1); }
    for (int u = 0; u < AH_BOUND; u++) CHECK(is_changed[u] > 0 && of_pool[u].kib == (double)is_changed[u] / 1024 && of_pool[u].frames == is_frames[u]);
    CHECK(!lost && uncopied == is_uncopied / 1024 / (double)frames);
    CHECK(reads == m_reads && early == m_early && early_kib == (double)m_bytes / 1024 && early_new == m_new && m_new > 5 && m_early > m_new);
    CHECK(small_all == m_small && small_early == m_small_early && small_new == m_small_new && m_small_new > 5);
    for (int k = 0; k < AHW_N; k++) CHECK(results[k] == m_results[k] && results[k] > 5);
    printf("%llu frames, %llu late, %llu KiB changed of %llu KiB in use, %llu of %llu reads too soon\n", (unsigned long long)frames, (unsigned long long)model_late,
           (unsigned long long)is_changed[11] >> 10, (unsigned long long)is_read[11] >> 10, (unsigned long long)early, (unsigned long long)reads);
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    measures();
    check();
    puts("ahead_test: ok");
    return 0;
}
