// Runs runtime/vk_shmerge.c between a program and an imitated GPU that works through its queue later. Every word of the
// memory belongs to the CPU, to the GPU, or to both; the first two must never lose a write, whoever writes next to them.
// Compile with a runtime file's flags: clang <flags> tests/shmerge_test.c runtime/vk_shmerge.c <platform> -o t && ./t
#include "vk_shmerge.h"
#include "host.h"
#include "platform/platform.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { printf("line %d: %s\n", __LINE__, #c); fflush(stdout); _Exit(1); } } while (0)
void rt_fatal(const char *f, ...) { va_list a; va_start(a, f); vprintf(f, a); puts(" (fatal)"); fflush(stdout); _Exit(2); }
void rt_log(const char *f, ...) { (void)f; }
enum { PAGES = 24, POOLS = 3, PER_POOL = PAGES / POOLS, WORDS = PAGES * 1024 };
static _Alignas(4096) uint32_t guest[WORDS];
static uint64_t thaw_lo, thaw_hi;
void mem_thaw(uint64_t a, uint64_t n) { thaw_lo = a, thaw_hi = a + n; }

static uint64_t x = 88172645463325252ull;
static uint32_t rnd(uint32_t n) { x ^= x << 13, x ^= x >> 7, x ^= x << 17; return (uint32_t)(x >> 24) % n; }
static int owner(uint32_t w) { uint32_t h = w * 2654435761u >> 28; return h < 9 ? 0 : h < 14 ? 1 : 2; }     // CPU, GPU, both
static uint32_t counter = 1;

typedef struct { SmPool p; uint32_t *shadow, first; uint64_t used, late; uint8_t dirty[PER_POOL]; } Pool;
static Pool pools[POOLS];
static uint32_t cpu_word[WORDS], gpu_word[WORDS];       // the newest write of each side

// The queue. A late copy has its bytes with it, as in a staging buffer.
enum { LATE, WRITE, SEEN, END };
typedef struct { int what, pool; uint32_t id, from, n, *bytes, serial; uint64_t value; } Op;
static Op queue[1 << 16];
static uint32_t head, tail;
static uint64_t done;
typedef struct { uint64_t lo, hi, value; int pool; uint32_t id, *wrote; } Note;
static Note notes[1 << 14];
static uint32_t nfirst, nlast;

static void push(Op o) { CHECK(tail - head < 65535); queue[tail++ & 65535] = o; }
static uint64_t addr(uint32_t w) { return (uintptr_t)&guest[w]; }

static const uint8_t *late(void *arg, uint64_t at, const uint8_t *bytes, uint64_t n) {
    uint32_t w = (uint32_t)((at - addr(0)) / 4), *b = malloc(n);
    Pool *p = arg;
    memcpy(b, bytes, n);
    push((Op){LATE, (int)(p - pools), p->p.id, w, (uint32_t)(n / 4), b, 0, 0});
    return (uint8_t *)b;
}

static uint64_t wasted, moved;
static void sync_pool(Pool *p, uint64_t value) {
    int later = p->late > done || (p->used > done && rnd(3));
    for (int i = 0; i < PER_POOL; i++) {
        if (!p->dirty[i]) continue;
        int k = i;
        while (k < PER_POOL && p->dirty[k]) p->dirty[k++] = 0;
        uint64_t n = sm_from_cpu(&p->p, p->p.lo + (uint64_t)i * 4096, p->p.lo + (uint64_t)k * 4096, later ? value : 0, done, late, p);
        moved += n, wasted += (uint64_t)(k - i) * 4096 - n;
        if (later && n) p->late = value;
        i = k;
    }
    p->used = value;
    uint32_t w = p->first + rnd(PER_POOL * 1024);
    while (owner(w)) w = p->first + rnd(PER_POOL * 1024);
    push((Op){SEEN, (int)(p - pools), p->p.id, w, 1, NULL, cpu_word[w], 0});
}

static uint32_t *staged[65536];
static int nstaged;
static void gpu_step(void) {
    if (head == tail) return;
    Op o = queue[head++ & 65535];
    Pool *p = &pools[o.pool];
    if (o.what == END) {        // the bytes go only when that was said
        done = o.value;
        sm_over(done);
        while (nstaged) memset(staged[--nstaged], 0xee, 4), free(staged[nstaged]);
        return;
    }
    uint32_t *s = p->shadow - p->first;
    if (p->p.id != o.id) {      // for a shadow that is gone
        if (o.what == LATE) staged[nstaged++] = o.bytes;
        else free(o.bytes);
        return;
    }
    if (o.what == LATE) memcpy(s + o.from, o.bytes, o.n * 4), staged[nstaged++] = o.bytes;
    if (o.what == SEEN) CHECK(s[o.from] >= o.serial);       // what the CPU wrote before the submission
    if (o.what == WRITE) {
        for (uint32_t w = o.from; w < o.from + o.n; w++)
            if (o.bytes[w - o.from]) {
                CHECK(owner(w) == 2 || s[w] == gpu_word[w]);
                s[w] = gpu_word[w] = o.bytes[w - o.from];
            }
        free(o.bytes);
    }
}

static void callback(void) {
    if (nfirst == nlast || notes[nfirst & 16383].value > done) return;
    Note *n = &notes[nfirst++ & 16383];
    Pool *p = &pools[n->pool];
    thaw_lo = thaw_hi = 0;
    uint32_t *a = &guest[(n->lo - addr(0)) / 4], *b = &guest[(n->hi - addr(0)) / 4 - 1];
    uint32_t before = a > guest ? a[-1] : 0, after = b < &guest[WORDS - 1] ? b[1] : 0;
    uint64_t wrote = sm_end(&p->p, n->lo, n->hi, done);
    CHECK((a == guest || a[-1] == before) && (b == &guest[WORDS - 1] || b[1] == after));
    if (p->p.id == n->id) {
        CHECK(!wrote || (thaw_lo <= n->lo && thaw_hi >= n->hi));
        uint32_t first = (uint32_t)((n->lo - addr(0)) / 4);
        for (uint32_t w = first; w < (n->hi - addr(0)) / 4; w++)
            if (n->wrote[w - first] && owner(w) == 1) CHECK(guest[w] >= n->wrote[w - first]);
    } else {
        CHECK(!wrote);
    }
    free(n->wrote);
}

static void renew(Pool *p, int first) {
    uint32_t w0 = (uint32_t)(p - pools) * PER_POOL * 1024;
    if (!first) {
        if (rnd(2)) while (head != tail) gpu_step();
        sm_pool_gone(p->p.id);
    }
    if (!p->shadow) p->shadow = malloc(PER_POOL * 4096);
    memcpy(p->shadow, guest + w0, PER_POOL * 4096);
    for (uint32_t w = w0; w < w0 + PER_POOL * 1024; w++) gpu_word[w] = guest[w];
    p->first = w0, p->used = p->late = 0;
    memset(p->dirty, 0, sizeof p->dirty);
    p->p = (SmPool){(uint8_t *)p->shadow, addr(w0), addr(w0) + PER_POOL * 4096, sm_pool_id()};
}

static void cpu_only_kept(void) {
    for (uint32_t w = 0; w < WORDS; w++) if (!owner(w)) CHECK(guest[w] == cpu_word[w]);
}

static void program(void) {
    uint64_t value = 1;
    int renewed = 0;
    for (int i = 0; i < POOLS; i++) renew(&pools[i], 1);
    for (int step = 0; step < 250000; step++) {
        int quiet = step / 10000 % 3 != 1;      // the GPU is not far behind, and most pages are not its
        Pool *p = &pools[rnd(POOLS)];
        uint32_t w = p->first + rnd(PER_POOL * 1024), n = 1 + rnd(rnd(5) ? 40 : 2500);
        if (w + n > p->first + PER_POOL * 1024) n = p->first + PER_POOL * 1024 - w;
        switch (rnd(16)) {
        case 0: case 1: case 2:         // the program writes single words, or a run
            for (uint32_t i = 0; i < n; i += 1 + (n > 60 ? rnd(30) : 0)) {
                if (owner(w + i) == 1) continue;
                if (!owner(w + i)) CHECK(guest[w + i] == cpu_word[w + i]);
                guest[w + i] = cpu_word[w + i] = ++counter;
                p->dirty[(w + i - p->first) / 1024] = 1;
            }
            break;
        case 3: {                       // a part: the pools it uses, then what it writes
            for (int i = 0; i < POOLS; i++) if (rnd(2)) sync_pool(&pools[i], value);
            for (int k = quiet ? !rnd(3) : rnd(6); k--;) {
                w = p->first + rnd(PER_POOL * 1024), n = 1 + rnd(rnd(4) ? 100 : 3000);
                if (rnd(3) == 0) w = p->first + 1024 * (w % 3) + 16, n = 700;    // the same buffer every time
                if (w + n > p->first + PER_POOL * 1024) n = p->first + PER_POOL * 1024 - w;
                if (nlast - nfirst > 16000 || !p->used) break;
                uint32_t *bytes = calloc(n, 4), *copy = malloc(n * 4);
                for (uint32_t i = 0; i < n; i += 1 + rnd(4)) if (owner(w + i)) bytes[i] = ++counter;
                memcpy(copy, bytes, n * 4);
                sm_begin(&p->p, addr(w), addr(w + n));
                notes[nlast++ & 16383] = (Note){addr(w), addr(w + n), value, (int)(p - pools), p->p.id, copy};
                push((Op){WRITE, (int)(p - pools), p->p.id, w, n, bytes, 0, 0});
                p->used = value;
                CHECK(sm_writing(addr(w), addr(w) + 1) && sm_writing(addr(w + n) - 1, addr(w + n)));
            }
            break;
        }
        case 4: if (rnd(3) == 0) push((Op){.what = END, .value = value++}); break;
        case 5: if (rnd(600) == 0) { push((Op){.what = END, .value = value++}); renew(p, 0), renewed++; } break;
        case 6: case 7: do callback(); while (quiet && nfirst != nlast && notes[nfirst & 16383].value <= done); break;
        default: do gpu_step(); while (quiet && head != tail && rnd(12));
        }
        if (step % 5000 == 0) cpu_only_kept();
        if (tail - head > 3000) while (tail - head > 100) gpu_step();
    }
    // Everything comes to rest: both sides hold the same
    push((Op){.what = END, .value = value++});
    while (head != tail) gpu_step();
    while (nfirst != nlast) callback();
    CHECK(!sm_writes() && !sm_writing(0, UINT64_MAX));
    for (int i = 0; i < POOLS; i++) sync_pool(&pools[i], value);
    push((Op){.what = END, .value = value});
    while (head != tail) gpu_step();
    cpu_only_kept();
    for (int i = 0; i < POOLS; i++) CHECK(!memcmp(pools[i].shadow, guest + pools[i].first, PER_POOL * 4096));
    printf("%llu submissions, %d pools made again, %.1f MiB moved, %.1f MiB of written pages left alone\n", (unsigned long long)value,
           renewed, moved / 1048576.0, wasted / 1048576.0);
    CHECK(renewed > 3 && moved > 1 << 20 && wasted > 1 << 20);
}

static uint8_t kept[3][4096];
static const uint8_t *keep(void *arg, uint64_t at, const uint8_t *bytes, uint64_t n) { (void)at; return memcpy(arg, bytes, n); }

// Two pools over the same memory, each with a shadow of its own; and ranges that begin and end inside a word.
static void small_cases(void) {
    static uint32_t a[1024], b[1024];
    memset(guest, 0, 4096), memset(a, 0, sizeof a), memset(b, 0, sizeof b);
    SmPool pa = {(uint8_t *)a, addr(0), addr(1024), sm_pool_id()}, pb = {(uint8_t *)b, addr(0), addr(1024), sm_pool_id()};
    sm_begin(&pa, addr(0), addr(8));
    a[1] = 5, b[2] = 6;
    CHECK(!sm_end(&pb, addr(0), addr(8), 0) && !guest[1] && !guest[2] && !sm_writes());
    sm_begin(&pa, addr(4) + 1, addr(5) + 2);
    a[4] = a[5] = a[6] = 0x11111111;
    CHECK(sm_end(&pa, addr(4) + 1, addr(5) + 2, 0) == 5);
    CHECK(guest[4] == 0x11111100 && guest[5] == 0x1111 && !guest[6]);
    sm_begin(NULL, 0x1000, 0x2000);         // no pool: only noted
    CHECK(sm_writing(0x1fff, 0x3000) && !sm_writing(0x2000, 0x3000) && !sm_end(NULL, 0x1000, 0x2000, 0));
    CHECK(!sm_end(&pa, addr(4), addr(5), 0));       // never begun

    // Two late copies of a page, the first is over, and only then the GPU begins to write there
    for (uint32_t v = 1; v <= 2; v++) {
        guest[7] = v;
        CHECK(sm_from_cpu(&pa, pa.lo, pa.hi, v, 0, keep, &kept[v]) == 4096);
    }
    memcpy(a, kept[1], 4096);       // the GPU made the first
    sm_over(1), memset(kept[1], 0xee, 4096);
    sm_begin(&pa, addr(0), addr(100));
    memcpy(a, kept[2], 4096);
    guest[7] = 3, a[9] = 4;
    CHECK(sm_end(&pa, addr(0), addr(100), 2) == 4 && guest[7] == 3 && guest[9] == 4);
}

// A thread of the program writes and looks at its own words the whole time.
static int over;
static uint64_t rounds;
static void own_words(void *arg) {
    (void)arg;
    static uint32_t mine[1024];
    memcpy(mine, guest, sizeof mine);
    while (!__atomic_load_n(&over, __ATOMIC_RELAXED)) {
        for (uint32_t w = 0; w < 1024; w++) {
            if (owner(w)) continue;
            CHECK(__atomic_load_n(&guest[w], __ATOMIC_RELAXED) == mine[w]);
            __atomic_store_n(&guest[w], ++mine[w], __ATOMIC_RELAXED);
        }
        rounds++;
    }
}

static void together(void) {
    memset(guest, 0, sizeof guest);
    static uint32_t shadow[1024];
    SmPool p = {(uint8_t *)shadow, addr(0), addr(1024), sm_pool_id()};
    PlatThread *t = plat_thread_new(own_words, NULL, "program");
    uint64_t value = 1;
    for (uint64_t t0 = plat_now_ms(); plat_now_ms() - t0 < 1000; value++) {
        sm_begin(&p, addr(8), addr(1000));
        sm_from_cpu(&p, p.lo, p.hi, 0, value - 1, NULL, NULL);
        for (uint32_t w = 8; w < 1000; w += 3) if (owner(w)) shadow[w]++;
        sm_end(&p, addr(8), addr(1000), value);
    }
    over = 1;
    plat_thread_join(t);
    printf("%llu rounds beside %llu rounds of a program\n", (unsigned long long)value, (unsigned long long)rounds);
    CHECK(value > 1000 && rounds > 1000);
}

int main(void) {
    program();
    sm_reset();
    small_cases();
    together();
    sm_reset();
    puts("ok");
    return 0;
}
