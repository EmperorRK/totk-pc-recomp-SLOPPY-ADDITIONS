// Runs runtime/vk_texage.c against a game that makes, releases and takes back textures on shared storage: whatever goes
// must be something nobody misses, by a plain look at the whole history, and enough must go.
// Compile with a runtime file's flags: clang <flags> tests/texage_test.c runtime/vk_texage.c -o t && ./t
#include "vk_texage.h"
#include "cfg.h"
#include "host.h"
#include "platform/platform.h"
#include "vk.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { printf("step %d line %d: %s\n", step, __LINE__, #c); fflush(stdout); _Exit(1); } } while (0)
static int step;
void rt_log(const char *f, ...) { (void)f; }
void rt_fatal(const char *f, ...) { printf("%s\n", f); _Exit(2); }
const char *cfg_get(const char *n) { return !strcmp(n, "TOTK_TEX_RELEASED_MIB") ? "1" : NULL; }
static uint64_t used;
int vk_mem_vram(uint64_t *u, uint64_t *b, int *e) { *u = used, *b = 100 << 20, *e = 1; return 1; }

static uint64_t x = 88172645463325252ull;
static uint32_t rnd(uint32_t n) { x ^= x << 13, x ^= x >> 7, x ^= x << 17; return (uint32_t)(x >> 24) % n; }

enum { N = 4000 };
typedef struct { VkaItem i; int there, released, refills; uint64_t at, back, bytes; } T;   // at: released; back: made or taken back (step order)
static T t[N];
static uint64_t ms = 1000, clock_, sum;
static uint32_t sub = 1;
static int count;
static enum { NEVER, SOME, HARDEST } may;   // what may go now
static int went, went_taken, went_other;
static uint64_t freed, last;
static int starts;

static int taken_over(const T *a) {
    for (int k = 0; k < N; k++)
        if (t[k].there && t[k].back > a->at && t[k].i.addr < a->i.addr + a->i.size && a->i.addr < t[k].i.addr + t[k].i.size) return 1;
    return 0;
}
static int quiet(const T *a) { return a->i.own && (!a->i.bound || sub - a->i.bound >= 600); }
static int by_take(const T *a) { return ms - a->i.ms >= 30000 && quiet(a) && taken_over(a); }
static int by_refill(const T *a) { return ms - a->i.ms >= 5000 && a->refills; }

static void gone(T *a) {
    vka_gone(&a->i);
    if (a->released) count--, sum -= a->bytes;
    a->there = 0;
}
static void drop(VkaItem *i) {
    T *a = (T *)i;   // i is its first member
    CHECK(may != NEVER && a->there && a->released);
    int one = by_take(a), two = by_refill(a);
    if (!one && !two) {
        CHECK(may == HARDEST && count > 3072);   // the oldest of too many, whatever it is
        for (int k = 0; k < N; k++) CHECK(!t[k].there || !t[k].released || t[k].at >= a->at);
        went_other++;
    } else {
        went++, went_taken += one, freed += a->bytes;
        if (a->at < last) CHECK(++starts == 1);   // each of the two kinds from the oldest on
        last = a->at;
    }
    gone(a);
}
static void begin(int what) { may = what, went = went_taken = went_other = 0, freed = last = 0, starts = 0; }

int main(int argc, char **argv) {
    int steps = argc > 1 ? atoi(argv[1]) : 120000, pressures = 0, idle = 0, ooms = 0, hard = 0, dropped = 0;
    vka_init(drop);
    for (; step < steps; step++) {
        T *a = &t[rnd(N)];
        int many = step / 20000 % 2;   // every other stretch the game releases more than it takes back
        begin(NEVER);
        switch (rnd(8)) {
        case 0: case 1:
            if (!a->there) {
                memset(a, 0, sizeof *a);
                a->i.addr = 4096 * (1 + rnd(3000)), a->i.size = 4096 * (1 + rnd(rnd(20) ? 4 : 40)), a->i.own = many ? !rnd(30) : rnd(5) != 0;
                a->there = 1, a->back = ++clock_;
                vka_made(&a->i);
            } else if (a->released && !many) {
                vka_back(&a->i);
                a->released = 0, a->back = ++clock_, count--, sum -= a->bytes;
            }
            break;
        case 2: case 3: case 4:
            if (a->there && !a->released) {
                a->released = 1, a->at = ++clock_, a->bytes = a->i.own ? a->i.size : 0, a->refills = !rnd(many ? 60 : 4), count++, sum += a->bytes;
                begin(HARDEST);
                vka_release(&a->i, a->bytes, a->refills);
                CHECK(went <= 32 + (count + went - 2048 > 64 ? count + went - 2048 : 64) && count <= 3072 && (!went || count + went > 2048));
                hard += went_other, dropped += went;
            }
            break;
        case 5:
            if (a->there) a->i.bound = sub;
            break;
        case 6:
            if (a->there && !rnd(many ? 200 : 20)) gone(a);
            break;
        default: {
            ms += rnd(many ? 30 : 400), sub++;
            int full = !rnd(3);
            used = full ? 95ull << 20 : 0;
            uint64_t need = sum > 1 << 20 ? sum - (1 << 20) : 0;
            if (full && need < 5 << 20) need = 5 << 20;
            begin(need && sub % 8 == 0 ? SOME : NEVER);
            vka_submit(sub, ms);
            CHECK(went <= 32);
            dropped += went;
            if (may == SOME) {   // stops short only when no more may go
                pressures++;
                if (freed < need && went < 32) {
                    int left = 0, left_taken = 0;
                    for (int k = 0; k < N; k++) if (t[k].there && t[k].released) left += by_refill(&t[k]), left_taken += by_take(&t[k]);
                    CHECK(!left);
                    idle = left_taken ? idle + 1 : 0;   // it rests a while after a search in vain
                    CHECK(idle <= 9);
                } else idle = 0;
            }
            if (!rnd(400)) {
                begin(SOME);
                vka_out_of_memory();
                CHECK(went <= 256);
                if (went < 256) for (int k = 0; k < N; k++) CHECK(!t[k].there || !t[k].released || (!by_refill(&t[k]) && !by_take(&t[k])));
                ooms++, dropped += went;
            }
            if (!rnd(100)) begin(NEVER), vka_log(1);
        }
        }
        for (int k = step % 50 ? N : 0; k < N; k++) CHECK(!t[k].there || t[k].released == t[k].i.released);
    }
    printf("%d dropped, %d past the hard limit, %d times out of memory\n", dropped, hard, ooms);
    CHECK(dropped > 100 && hard > 10 && ooms > 10);
    printf("ok: %d steps, %d looks\n", step, pressures);
}
