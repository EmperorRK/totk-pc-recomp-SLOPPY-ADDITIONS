// Runs runtime/vk_report.c against a model game and a GPU that finishes submissions late.
//     clang <flags of a runtime file> tests/report_test.c runtime/vk_report.c -o t && ./t
#include "vk_report.h"
#include "host.h"
#include "nvn_api.h"
#include "vk.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { printf("line %d: %s\n", __LINE__, #c); fflush(stdout); _Exit(1); } } while (0)
static uint32_t seed = 11;
static uint32_t rnd(uint32_t n) { seed ^= seed << 13, seed ^= seed >> 17, seed ^= seed << 5; return seed % n; }
static uint64_t now = 5000000000000ull, done;
uint64_t kern_now_ns(void) { return now; }
uint64_t vk_sync_fence_done(void) { return done; }
void rt_fatal(const char *f, ...) { printf("fatal: %s\n", f); fflush(stdout); _Exit(2); }
void rt_log(const char *f, ...) { (void)f; }
int vk_mem_counting;
void vk_mem_count_add(int c, int u, uint64_t b) { (void)c, (void)u, (void)b; }

static _Alignas(16) NVNcounterData mem[4096];
int vk_mem_resolve(uint64_t a, uint64_t n, VkMemSpan *m) {
    memset(m, 0, sizeof *m);
    return a >= (uintptr_t)mem && a + n <= (uintptr_t)(mem + 4096);
}
static struct { uint64_t fence; void (*fn)(void *); void *arg; } queue[8192];
static int nq;
void vk_completion_add(uint64_t f, void (*fn)(void *), void *arg) { CHECK(nq < 8192); queue[nq].fence = f, queue[nq].fn = fn, queue[nq++].arg = arg; }
static void finish(uint64_t upto) {
    int i = 0;
    for (; i < nq && queue[i].fence <= upto; i++) now += rnd(2000), queue[i].fn(queue[i].arg);
    memmove(queue, queue + i, sizeof *queue * (size_t)(nq - i)), nq -= i;
    done = upto;               // told once all is written, as vk_sync.c does
}
#define AT(i) ((uintptr_t)&mem[i])

static void events(void) {
    static volatile uint32_t v;
    uint32_t want = 0;
    for (int i = 0; i < 1000; i++) {
        p_signal_event e = {&v, rnd(2) ? NVN_EVENT_SIGNAL_MODE_ADD : NVN_EVENT_SIGNAL_MODE_WRITE, rnd(100)};
        uint32_t was = v;
        vkr_event(done + 1, &e);
        CHECK(v == was);          // not before the GPU is there
        finish(done + 1);
        want = e.mode == NVN_EVENT_SIGNAL_MODE_ADD ? want + e.value : e.value;
        CHECK(v == want);
    }
}

// Conditions against a plain list of what was asked for.
static void conditions(void) {
    enum { N = 300 };
    static struct { uint64_t fence; int samples; } last[N + 1];
    uint64_t fence = done + 1;
    int drawn = 0, skipped = 0;
    for (int step = 0; step < 200000; step++) {
        int i = (int)rnd(N);
        if (step % 5000 > 4000) i = (int)rnd(8) * 32;      // many in the same places
        switch (rnd(6)) {
        case 0: case 1:
            last[i].samples = (int)rnd(2), last[i].fence = fence;
            if (last[i].samples) mem[i].counter = rnd(3);   // an older count, which nobody may believe
            else vkr_time(fence, AT(i));
            vkr_expect(AT(i), fence, last[i].samples);
            break;
        case 2:
            fence++;
            if (rnd(2)) finish(fence - 1 - rnd(2));
            for (int k = 0; k < N; k++)
                if (last[k].samples && last[k].fence <= done) last[k].samples = 0, mem[k].counter = rnd(2);
            break;
        default: {
            if (rnd(2)) i &= ~1;
            p_render_cond c = {.mode = (int)rnd(2), .addr = AT(i)};
            uint64_t v[2];
            int sure = 1;
            for (int k = 0; k < 2; k++) {
                int coming = last[i + k].fence > done;
                if (coming && last[i + k].samples) sure = 0;
                v[k] = coming ? 0 : mem[i + k].counter;
            }
            int must = !sure || (c.mode ? v[0] != v[1] : v[0] == v[1]);
            CHECK(vkr_condition(&c) == must);
            drawn += must, skipped += !must;
        }
        }
    }
    CHECK(drawn > 10000 && skipped > 10000);
    p_render_cond c = {.mode = 1, .addr = 0x1000};
    CHECK(vkr_condition(&c) == 1);
    c.addr = AT(4095);                                       // its second count is outside
    CHECK(vkr_condition(&c) == 1);
    c.addr = RT_GPU_VA_BASE + 64;
    CHECK(vkr_condition(&c) == 1);
    finish(fence);
}

// The game's clock of a frame: a begin and an end report, read some updates later end first, then both zeroed. Whatever the
// GPU's delay, the difference it gets lies between 0 and the true one.
static void times(void) {
    enum { SLOTS = 4 };
    uint64_t fence = done + 1, wraps = 0, exact = 0, n = 0;
    for (int i = 0; i < 100; i++) CHECK(vk_counter_timestamp(AT(i), i) == (uint64_t)i);   // no late wait yet: as it is
    for (int f = 0; f < 60000; f++) {
        int slot = f % SLOTS, read = (f + SLOTS - 2) % SLOTS;
        for (int k = 0; k < 2; k++) {
            vkr_time(fence, AT(2 * slot + k)), vkr_expect(AT(2 * slot + k), fence, 0);
            fence++;
        }
        now += 1000000 + rnd(9000000);
        uint64_t to = fence - 1 - rnd(9);
        if (to > done) finish(to);
        vk_counter_frame();
        if (rnd(2)) { to = done + rnd(3); if (to >= fence) to = fence - 1; finish(to); }     // the GPU goes on meanwhile
        if (f < 8) continue;
        uint64_t raw[2] = {mem[2 * read].timestamp, mem[2 * read + 1].timestamp};
        if (!rnd(4) && done + 1 < fence) finish(done + 1 + rnd((uint32_t)(fence - done - 1)));   // written after the game read the word
        uint64_t end = vk_counter_timestamp(AT(2 * read + 1), raw[1]);
        if (!rnd(4)) { to = done + 1; if (to < fence) finish(to); }
        uint64_t begin = vk_counter_timestamp(AT(2 * read), mem[2 * read].timestamp), d = end - begin;
        CHECK(end && begin);
        if (d >> 63) printf("frame %d: end %llu begin %llu\n", f, (unsigned long long)end, (unsigned long long)begin);
        CHECK(!(d >> 63));
        wraps += raw[1] - raw[0] > 1ull << 63 || !raw[1];
        exact += end == raw[1] && begin == raw[0], n++;
        mem[2 * read].timestamp = mem[2 * read + 1].timestamp = 0;
    }

    CHECK(!mem[100].timestamp && vk_counter_timestamp(AT(100), 0));   // nothing was ever reported there
    CHECK(wraps > 1000 && exact > 1000 && n > 50000);
    finish(fence);
}

int main(void) {
    // the unit: 12 ticks for 625 ns, as whole numbers without an overflow
    now = 625ull * 4000000000000000ull + 624;
    vkr_write(AT(9), 77);
    CHECK(mem[9].counter == 77 && mem[9].timestamp == 12ull * 4000000000000000ull + 11);
    now = 5000000000000ull;
    vkr_write(AT(9), 0);
    events();
    mem[5].counter = 9;
    vkr_time(done + 1, AT(5));
    finish(done + 1);
    CHECK(!mem[5].counter && mem[5].timestamp);
    memset(mem, 0, sizeof mem);
    conditions();
    memset(mem, 0, sizeof mem);
    times();
    vk_counter_log();
    printf("ok\n");
    return 0;
}
