// The exclusive loads and stores of runtime/cpu_atomic.h: their rules one by one, then many threads at once. Built and
// run by tests/excl_mt.py.
//
//     excl_mt <threads> <rounds>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>

#include "cpu.h"

static int faults;
static void expect(int holds, int bits, const char *what) {
    if (!holds) faults++, printf("%d bits: %s\n", bits, what);
}

// One size as functions of a pair of 64-bit halves; only the pair of registers has an upper one
typedef struct { uint64_t low, high; } Pair;
typedef struct { int bits; Pair (*load)(Cpu *, void *); int (*store)(Cpu *, void *, Pair); } Size;
#define SIZE(BITS)                                                                                                       \
    static Pair load##BITS(Cpu *c, void *p) { return (Pair){ldx##BITS(c, (uintptr_t)p), 0}; }                            \
    static int store##BITS(Cpu *c, void *p, Pair v) { return (int)stx##BITS(c, (uintptr_t)p, v.low); }
SIZE(8) SIZE(16) SIZE(32) SIZE(64)
static Pair load128(Cpu *c, void *p) {
    __uint128_t v = ldxp128(c, (uintptr_t)p);
    return (Pair){(uint64_t)v, (uint64_t)(v >> 64)};
}
static int store128(Cpu *c, void *p, Pair v) { return (int)stxp128(c, (uintptr_t)p, v.low, v.high); }
static const Size SIZES[] = {{8, load8, store8}, {16, load16, store16}, {32, load32, store32}, {64, load64, store64}, {128, load128, store128}};
enum { SIZE_COUNT = sizeof SIZES / sizeof *SIZES };

// ---------------------------------------------------------------- the rules, with two processors taking turns

static union { __uint128_t whole[4]; uint64_t half[8]; uint8_t byte[64]; } cell __attribute__((aligned(64)));

static int is(Pair a, Pair b) { return a.low == b.low && a.high == b.high; }
static Pair peek(const Size *s, void *p) {
    Cpu other = {0};
    return s->load(&other, p);
}
static int untouched(const Size *s) {   // all but the object in the middle
    for (int i = 0; i < 64; i++)
        if ((i < 16 || i >= 16 + s->bits / 8) && cell.byte[i] != 0xc3) return 0;
    return 1;
}

static int rules(const Size *s) {
    int bits = s->bits, aba;
    uint64_t mask = bits >= 64 ? ~0ull : (1ull << bits) - 1;
    Pair one = {0x8182838485868788ull & mask, bits == 128 ? 0x9192939495969798ull : 0}, two = {~one.low & mask, bits == 128 ? ~one.high : 0};
    Cpu a = {0}, b = {0};
    a.excl_addr = b.excl_addr = NO_RESERVATION;
    void *p = &cell.byte[16], *q = &cell.byte[32];
    memset(&cell, 0xc3, sizeof cell);
    Pair start = peek(s, p);

    expect(s->store(&a, p, one) == 1 && is(peek(s, p), start), bits, "a store without a load before it");
    expect(is(s->load(&a, p), start), bits, "the loaded value");
    expect(s->store(&a, p, one) == 0 && is(peek(s, p), one), bits, "a store after a load");
    expect(untouched(s), bits, "the store changed memory beside it");
    expect(s->store(&a, p, two) == 1 && is(peek(s, p), one), bits, "a second store after one load");
    s->load(&a, p), s->store(&a, p, one);   // now memory still holds what was loaded
    expect(s->store(&a, p, two) == 1 && is(peek(s, p), one), bits, "a second store after one that wrote the same value");

    s->load(&a, p);
    expect(s->store(&a, q, two) == 1 && peek(s, q).low == start.low, bits, "a store to another address");
    s->load(&a, p), s->load(&a, q);
    expect(s->store(&a, p, two) == 1 && is(peek(s, p), one), bits, "a store after a later load elsewhere");
    s->load(&a, p), a.excl_addr = NO_RESERVATION;   // what CLREX becomes
    expect(s->store(&a, p, two) == 1 && is(peek(s, p), one), bits, "a store after CLREX");

    s->load(&a, p), s->load(&b, p);
    expect(s->store(&b, p, two) == 0, bits, "the store of the other processor");
    expect(s->store(&a, p, start) == 1 && is(peek(s, p), two), bits, "a store after the other processor's");
    expect(s->store(&a, p, start) == 1 && is(peek(s, p), two), bits, "a store after one that failed");
    for (int half = 0; half < 1 + (bits == 128); half++) {   // a change in just one half, or in just the highest bit
        s->load(&a, p);
        Pair other = s->load(&b, p);
        *(half ? &other.high : &other.low) ^= 1ull << (bits >= 64 ? 63 : bits - 1);
        s->store(&b, p, other);
        expect(s->store(&a, p, start) == 1 && is(peek(s, p), other), bits, half ? "a change of the upper half" : "a change of the highest bit");
    }

    // Arm's monitor also sees a value that was changed and changed back. This one is known not to: it is said, not judged.
    Pair before = s->load(&a, p);
    s->load(&b, p), s->store(&b, p, one), s->load(&b, p), s->store(&b, p, before);
    aba = s->store(&a, p, two) == 0;
    return aba;
}

// ---------------------------------------------------------------- many threads

static int threads, rounds;
static const Size *size;
static pthread_barrier_t together;   // each part begins with all threads there
static struct { uint64_t word __attribute__((aligned(64))); uint64_t inside __attribute__((aligned(64))); } lock;
static int32_t highest, lowest;
static uint32_t highest_unsigned, lowest_unsigned;

typedef struct { pthread_t id; int number; long torn, backwards, crowded; } Worker;

static void *work(void *arg) {
    Worker *w = arg;
    Cpu c = {0};
    void *p = &cell.byte[16];
    pthread_barrier_wait(&together);

    // Counting: no step may get lost. The upper half counts three times as fast, so halves of two different stores show.
    for (int i = 0; i < rounds; i++) {
        Pair v;
        do {
            v = size->load(&c, p);
            if (size->bits == 128 && v.high != 3 * v.low) w->torn++;
        } while (size->store(&c, p, (Pair){v.low + 1, v.high + 3}));
    }
    if (size->bits != 64) return NULL;

    // A lock as the game has them: exclusive to take it, store-release to give it back. What it guards is a plain number.
    pthread_barrier_wait(&together);
    for (int i = 0; i < rounds; i++) {
        do {
            while (ldx64(&c, (uintptr_t)&lock.word)) _mm_pause();
        } while (stx64(&c, (uintptr_t)&lock.word, (uint64_t)w->number + 1));
        lock.inside++;
        if (lda64((uintptr_t)&lock.word) != (uint64_t)w->number + 1) w->crowded++;
        stl64((uintptr_t)&lock.word, 0);
    }

    // Higher and lower: what a thread sees never goes back, neither behind what it saw nor behind what it gave
    pthread_barrier_wait(&together);
    int32_t high = INT32_MIN, low = INT32_MAX;
    uint32_t above = 0, below = UINT32_MAX;
    for (int i = 0; i < rounds; i++) {
        int32_t v = i * threads + w->number - rounds, seen_high = (int32_t)atomic_smax32((uintptr_t)&highest, (uint32_t)v);
        int32_t seen_low = (int32_t)atomic_smin32((uintptr_t)&lowest, (uint32_t)-v);
        uint32_t mine_above = 0x7ffff000u + (uint32_t)v + (uint32_t)rounds, mine_below = 0x80000fffu - (uint32_t)v - (uint32_t)rounds;
        uint32_t seen_above = atomic_umax32((uintptr_t)&highest_unsigned, mine_above);
        uint32_t seen_below = atomic_umin32((uintptr_t)&lowest_unsigned, mine_below);
        w->backwards += (seen_high < high) + (seen_low > low) + (seen_above < above) + (seen_below > below);
        high = seen_high > v ? seen_high : v, low = seen_low < -v ? seen_low : -v;
        above = seen_above > mine_above ? seen_above : mine_above, below = seen_below < mine_below ? seen_below : mine_below;
    }
    return NULL;
}

static void crowd(const Size *s) {
    static Worker worker[64];
    memset(&cell, 0, sizeof cell);
    size = s;
    pthread_barrier_init(&together, NULL, (unsigned)threads);
    lock.word = lock.inside = 0;
    highest = INT32_MIN, lowest = INT32_MAX, highest_unsigned = 0, lowest_unsigned = UINT32_MAX;
    for (int i = 0; i < threads; i++) {
        worker[i] = (Worker){.number = i};
        pthread_create(&worker[i].id, NULL, work, &worker[i]);
    }
    long torn = 0, backwards = 0, crowded = 0;
    for (int i = 0; i < threads; i++) {
        pthread_join(worker[i].id, NULL);
        torn += worker[i].torn, backwards += worker[i].backwards, crowded += worker[i].crowded;
    }
    pthread_barrier_destroy(&together);
    uint64_t steps = (uint64_t)threads * rounds, mask = s->bits >= 64 ? ~0ull : (1ull << s->bits) - 1;
    Pair end = peek(s, &cell.byte[16]);
    printf("%d bits: %d threads counted to %llu of %llu\n", s->bits, threads, (unsigned long long)end.low, (unsigned long long)(steps & mask));
    expect(end.low == (steps & mask) && (s->bits < 128 || end.high == 3 * steps), s->bits, "steps were lost");
    expect(!torn, s->bits, "the halves of a pair came from two stores");
    if (s->bits != 64) return;
    int32_t last = (rounds - 1) * threads + threads - 1 - rounds;
    expect(lock.inside == steps && !crowded, 64, "two threads held the lock at once");
    expect(highest == last && lowest == -last, 32, "the highest or the lowest signed number");
    expect(highest_unsigned == 0x7ffff000u + (uint32_t)last + (uint32_t)rounds && lowest_unsigned == 0x80000fffu - (uint32_t)last - (uint32_t)rounds, 32,
           "the highest or the lowest unsigned number");
    expect(!backwards, 32, "a highest or lowest number went back");
}

int main(int argc, char **argv) {
    threads = argc > 1 ? atoi(argv[1]) : 8;
    rounds = argc > 2 ? atoi(argv[2]) : 100000;
    if (threads < 1 || threads > 64 || rounds < 1) return 2;
    int unnoticed = 0;
    for (int i = 0; i < SIZE_COUNT; i++) unnoticed += rules(&SIZES[i]);
    for (int i = 0; !faults && i < SIZE_COUNT; i++) crowd(&SIZES[i]);   // with a broken rule the threads may never get done
    printf("known limit: a value that was changed and changed back goes unnoticed in %d of %d sizes\n", unnoticed, SIZE_COUNT);
    printf("%d faults\n", faults);
    return faults != 0;
}
