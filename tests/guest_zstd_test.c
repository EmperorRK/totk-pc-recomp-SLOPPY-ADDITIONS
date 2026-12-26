// The host's zstd in place of the game's (runtime/guest_zstd.c, ov_zstd.c), called through the two addresses on the patch
// page. Whatever the call, the game has to see what its own decoder would have given; the test's stand-in for that one is
// libzstd with error codes of its own. No game files.
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#endif
#define RT_PATCH_PAGE 0x7004642000ull
#define rt_game_version version_of_the_build   // the test takes both versions in turn
#include "host.h"
#undef rt_game_version
static int rt_game_version;
#include "ov_zstd.c"
#define ZSTD_STATIC_LINKING_ONLY
#include <zstd.h>

#define T_HOST
#include "audio_cat.h"
#include "files_test.h"
#include "loadtime.h"
#include "platform/platform.h"

// ---- memory at addresses the game could have; the page after END cannot be read
#define BASE 0x7100000000ull
enum { SPAN = 68 << 20, PAGE = 4096 };
#define END (BASE + SPAN)
static uint8_t *mem(uint64_t a) { return (uint8_t *)(uintptr_t)a; }
static void memory(void) {
#ifdef _WIN32
    int ok = VirtualAlloc(mem(BASE), SPAN, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE) == mem(BASE);
#else
    int ok = mmap(mem(BASE), SPAN, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) == mem(BASE);
#endif
    if (!ok) printf("no memory at the test's address\n"), exit(1);
}
int mem_guest_readable(uint64_t a, uint64_t n) { return a >= BASE && a <= END && n <= END - a; }

// ---- the rest of the game
static int check_on;
int cfg_bool(const char *k) { return !strcmp(k, "TOTK_ZSTD_CHECK") && check_on; }
uint64_t kern_now_ns(void) { return plat_now_ns(); }
static GuestFn multi, ddict;
void rt_register_host(uint64_t at, GuestFn f) { *(at == RT_PATCH_PAGE + 0xff0 ? &multi : &ddict) = f; }
static int away, back, left, scanned, category;
int kern_host_track;
typedef struct { int preempt, depth; } Thread;   // the head of the kernel's (host.h)
static __thread Thread me;
int kern_core_away(void) { CHECK(me.depth == kern_host_track, "depth %d while away", me.depth); return __atomic_add_fetch(&away, 1, __ATOMIC_RELAXED), 1; }
void kern_core_back(int *a) { if (*a) __atomic_add_fetch(&back, 1, __ATOMIC_RELAXED), *a = 0; }
void kern_host_left(void *t) { CHECK(t == &me && !me.depth, "left at depth %d", me.depth), left++; }
int audio_cat_lookup(uint64_t a) { return (int)(a & 0xff); }
void audio_cat_scan_bars(uint64_t at, uint64_t n, int c) { (void)at, scanned = (int)n, category = c; }

// The game's decoder: right, but slower to say no, and its errors are other numbers.
static __thread int asked, broken, plain;   // broken: gives other bytes; plain: uses no dictionary
static __thread uint64_t asked_at;
uint64_t rt_call(Cpu *c, uint64_t fn, int n, ...) {
    uint64_t x[8] = {0};
    va_list a;
    va_start(a, n);
    for (int i = 0; i < n; i++) x[i] = va_arg(a, uint64_t);
    va_end(a);
    asked++, asked_at = fn;
    static __thread ZSTD_DCtx *d;
    if (!d) d = ZSTD_createDCtx();
    if (x[3] >= END || x[4] > END - x[3] || (x[2] && (!x[1] || x[1] >= END))) return c->x[0] = (uint64_t)-77;
    uint64_t with = n == 8 ? x[7] : x[5], head[3] = {0, x[5], x[6]};
    if (with && !plain) memcpy(head, mem(with), sizeof head);
    else if (n != 8) head[1] = head[2] = 0;
    if (plain) head[1] = head[2] = 0;
    uint8_t *in = malloc(x[4] + 1);   // so that an input inside the output has one meaning
    memcpy(in, mem(x[3]), x[4]);
    size_t r = ZSTD_decompress_usingDict(d, mem(x[1]), x[2], in, x[4], head[1] ? mem(head[1]) : NULL, head[2]);
    free(in);
    if (broken && !ZSTD_isError(r) && r) *mem(x[1]) ^= 1;
    return c->x[0] = ZSTD_isError(r) ? (uint64_t)-77 : r;
}

// ---- one call and what must come of it
typedef struct { uint64_t out, room, in, size, dict, dict_size, ddict; int short_form; } Ask;
enum { HOST, GAME, EITHER };
static uint64_t ask(const Ask *k, int by, const char *what) {
    _Alignas(64) Cpu cpu = {0}, *c = &cpu;
    c->thread = &me;
    uint64_t x[8] = {1, k->out, k->room, k->in, k->size, k->dict, k->dict_size, k->ddict};
    if (k->short_form) x[5] = k->ddict, x[6] = x[7] = 0xdead;
    memcpy(c->x, x, sizeof x);
    asked = 0;
    (k->short_form ? ddict : multi)(c);
    CHECK(by == EITHER ? asked <= 1 : asked == (by == GAME), "%s: the game's decoder was asked %d times", what, asked);
    if (asked) {
        uint64_t want = rt_game_version == 121 ? 0x70007bd0a0ull : 0x700003a1e0ull;
        CHECK(asked_at == want + 16 * !k->short_form, "%s: asked at %#llx", what, (unsigned long long)asked_at);
    }
    return c->x[0];
}

// ---- content that packs, and dictionaries for it
static void fill(uint8_t *p, size_t n, uint64_t seed) {
    static const char word[16][9] = {"Link", "Zelda", "ancient ", "Zonai", "0123", "shrine ", "sky", "\0\0\0\0", "Goron", "Rito ", "Zora", "Gerudo", "Korok", "depths ", "stone", "light"};
    size_t at = 0;
    while (at < n) {
        const char *w = word[t_rand(&seed) & 15];
        for (int i = 0; i < 5 && at < n; i++) p[at++] = (uint8_t)w[i];
        if (!(t_rand(&seed) & 15) && at < n) p[at++] = (uint8_t)t_rand(&seed);
    }
}
#define DICTS (BASE + (40ull << 20))
static uint64_t dict_at(int i) { return DICTS + (uint64_t)i * 65536; }
static uint64_t put_dict(uint64_t at, uint64_t size, uint64_t seed) {   // a ZSTD_DDict of the game; the content after it
    uint64_t head[3] = {0, at + 64, size};
    memcpy(mem(at), head, sizeof head), fill(mem(at + 64), size, seed);
    return at;
}
static size_t pack(uint64_t to, const uint8_t *from, size_t n, uint64_t dict, int level) {
    uint64_t head[3] = {0};
    if (dict) memcpy(head, mem(dict), sizeof head);
    ZSTD_CCtx *c = ZSTD_createCCtx();
    size_t z = ZSTD_compress_usingDict(c, mem(to), ZSTD_compressBound(n), from, n, dict ? mem(head[1]) : NULL, head[2], level);
    ZSTD_freeCCtx(c);
    return z;
}

// Random calls by one thread in its own part of the memory, with dictionaries they share.
typedef struct { uint64_t base, seed; } Part;
enum { THREADS = 6, SHARED = 6 };
static void random_calls(void *arg) {
    const Part *part = arg;
    uint64_t in = part->base, out = in + (2 << 20), s = part->seed;
    uint8_t *raw = malloc(600000), *want = malloc(700000);
    static int ready[SHARED];   // each shared dictionary is new to all threads at the same moment
    for (int i = 0; i < SHARED; i++) {
        fill(raw, 300, s);
        Ask k = {out, 300, in, pack(in, raw, 300, dict_at(i), 3), 0, 0, dict_at(i), 0};
        __atomic_add_fetch(&ready[i], 1, __ATOMIC_ACQ_REL);
        while (__atomic_load_n(&ready[i], __ATOMIC_ACQUIRE) < THREADS) {}
        CHECK(ask(&k, HOST, "a new dictionary") == 300 && !memcmp(mem(out), raw, 300), "a new dictionary, %d", i);
    }
    for (int i = 0; i < 260; i++) {
        size_t n = i % 9 == 0 ? t_rand(&s) % 3 : i % 7 == 0 ? 100000 + t_rand(&s) % 200000 : t_rand(&s) % 20000, z = 0, got = 0;
        int with = t_rand(&s) % 3, frames = 1 + t_rand(&s) % 3 % 2 * 2;
        uint64_t d = with ? dict_at((int)(t_rand(&s) % SHARED)) : 0, head[3] = {0};
        if (d) memcpy(head, mem(d), sizeof head);
        for (int f = 0; f < frames; f++) {
            fill(raw, n, s ^ (uint64_t)f), memcpy(want + got, raw, n), got += n;
            z += pack(in + z, raw, n, d, 1 + (int)(t_rand(&s) % 6));
            if (f == 1) t_le(t_le(mem(in + z), 0x184D2A50, 4), 5, 4), z += 13;   // a frame to skip
            if (got + n > 600000) break;
        }
        Ask k = {out, got + t_rand(&s) % 2 * 100, in, z, 0, 0, d, with == 2};
        if (with == 1 && t_rand(&s) % 2) k.ddict = 0, k.dict = head[1], k.dict_size = head[2];
        if (!with) k.short_form = (int)(t_rand(&s) % 2);
        memset(mem(out), 0x5a, got + 200);
        uint64_t r = ask(&k, HOST, "a good call");
        CHECK(r == got && !memcmp(mem(out), want, got) && mem(out)[k.room] == 0x5a, "%zu bytes in %d frames with %d: %lld", got, frames, with, (long long)r);
        // broken ones: the game's own answer and its error
        if (got && z > 20) {
            Ask b = k;
            if (i % 3 == 0) b.room = got - 1;
            else if (i % 3 == 1) b.size = z - 1 - t_rand(&s) % 8;
            else mem(in)[0] ^= 1;
            r = ask(&b, GAME, "a broken call");
            CHECK(r == (uint64_t)-77, "a broken call gives %lld", (long long)r);
        }
    }
    CHECK(!me.depth, "depth %d left", me.depth);
    free(raw), free(want);
}

static void dictionaries(void) {
    static uint8_t raw[5000];
    uint64_t in = BASE, out = BASE + (1 << 20), at = dict_at(10);
    fill(raw, sizeof raw, 5);
    // The same address with other contents, of the same size, at every place where only a part of it changes.
    for (int i = 0; i < 6; i++) {
        put_dict(at, 40000, 100 + (uint64_t)i);
        Ask k = {out, sizeof raw, in, pack(in, raw, sizeof raw, at, 3), 0, 0, at, 0};
        CHECK(ask(&k, HOST, "a dictionary at a used address") == sizeof raw && !memcmp(mem(out), raw, sizeof raw), "contents %d", i);
        if (i % 2) memset(mem(at), 0, 8), k.ddict = at + 32, memcpy(mem(at + 32), mem(at), 24), ask(&k, HOST, "another head");
    }
    // Small changes: a dictionary of one part, the first bytes, the last ones, and a shorter one at the same place.
    static const struct { uint64_t size, from, n; } change[] = {{400, 0, 0}, {400, 100, 300}, {30000, 0, 0}, {30000, 0, 64}, {30000, 29936, 64}, {20000, 0, 0}};
    for (int i = 0; i < 6; i++) {
        uint64_t to = dict_at(13), d = to + 64, head[3] = {0, d, change[i].size}, s = 70 + (uint64_t)i;
        if (change[i].size != 20000) for (uint64_t b = 0; b < (change[i].n ? change[i].n : change[i].size); b++) mem(d)[change[i].from + b] = (uint8_t)t_rand(&s);
        memcpy(mem(to), head, sizeof head);
        size_t n = change[i].size;   // bytes that do not pack, but are all in the dictionary
        memcpy(raw, mem(d), n > 200 ? 200 : n), memcpy(raw + 200, mem(d + n - 200), 200);
        Ask k = {out, 400, in, pack(in, raw, 400, to, 19), 0, 0, to, 0};
        CHECK(k.size < 200, "change %d: %zu bytes", i, (size_t)k.size);
        CHECK(ask(&k, HOST, "a changed dictionary") == 400 && !memcmp(mem(out), raw, 400), "change %d", i);
        k.dict = dict_at(1) + 64, k.dict_size = 5000;
        CHECK(ask(&k, HOST, "both kinds") == 400 && !memcmp(mem(out), raw, 400), "both kinds: the ZSTD_DDict counts");
    }
    fill(raw, sizeof raw, 5);
    // The same contents from another place, and one the game has freed since.
    memcpy(mem(dict_at(11) + 64), mem(at + 64), 40000);
    uint64_t head[3] = {0, dict_at(11) + 64, 40000};
    memcpy(mem(dict_at(11)), head, sizeof head);
    Ask k = {out, sizeof raw, in, pack(in, raw, sizeof raw, at, 3), 0, 0, dict_at(11), 0};
    CHECK(ask(&k, HOST, "a moved dictionary") == sizeof raw, "a moved dictionary");
    // Both kinds up to the last readable byte.
    fill(mem(END - 200), 200, 8), k.ddict = 0, k.dict = END - 200, k.dict_size = 200, k.size = pack(in, raw, sizeof raw, 0, 3);
    CHECK(ask(&k, HOST, "a dictionary at the end") == sizeof raw, "a dictionary at the end");
    memcpy(mem(END - 24), head, 24), k.ddict = END - 24;
    CHECK(ask(&k, HOST, "a head at the end") == sizeof raw, "a head at the end");
    // What is no dictionary. The stand-in would read these too, so it gets a call without any.
    size_t z = pack(in, raw, sizeof raw, 0, 3);
    static const char *const what[] = {"no contents", "no size", "contents that end outside", "a size over the limit", "contents above every address", "a head that ends outside"};
    for (int i = 0; i < 6; i++) {
        uint64_t bad[3] = {0, i == 0 ? 0 : i == 2 ? END - 32 : i == 4 ? RT_ADDRESS_LIMIT - 8 : BASE + 64, i == 1 ? 0 : i == 3 ? (64u << 20) + 1 : 64};
        uint64_t h = i == 5 ? END - 16 : dict_at(12);
        if (i < 5) memcpy(mem(h), bad, sizeof bad);
        Ask b = {out, sizeof raw, in, z, 0, 0, h, 1};
        plain = 1;
        CHECK(ask(&b, GAME, what[i]) == sizeof raw, "%s", what[i]);
        if (i == 2) b = (Ask){out, sizeof raw, in, z, END - 32, 64, 0, 0}, CHECK(ask(&b, GAME, "a plain one that ends outside") == sizeof raw, "plain");
        plain = 0;
    }
    // More than there is room for: the later ones stay with the game, the known ones do not.
    int host[2] = {0};
    for (int round = 0; round < 2; round++)
        for (int i = 20; i < 60; i++) {
            if (!round) put_dict(dict_at(i), 3000, 900 + (uint64_t)i);
            Ask m = {out, sizeof raw, in, pack(in, raw, sizeof raw, dict_at(i), 3), 0, 0, dict_at(i), i % 2};
            CHECK(ask(&m, EITHER, "one of many") == sizeof raw && !memcmp(mem(out), raw, sizeof raw), "dictionary %d", i);
            host[round] += !asked;
        }
    CHECK(host[0] > 4 && host[0] < 32 && host[1] == host[0], "%d then %d of 40 by the host", host[0], host[1]);
}

static void places(void) {
    static uint8_t raw[300000];
    uint64_t in = BASE, out = BASE + (1 << 20);
    fill(raw, sizeof raw, 9);
    size_t z = pack(in, raw, 5000, 0, 3);
    // an input inside its output, or the other way round, is the game's; one beside it is not
    const struct { int64_t from; int by; } at[] = {{0, GAME}, {100, GAME}, {4999, GAME}, {5000, HOST}, {-(int64_t)z, HOST}, {1 - (int64_t)z, GAME}, {-5, GAME}};
    for (int i = 0; i < 7; i++) {
        memmove(mem(out + 8000 + (uint64_t)at[i].from), mem(in), z);
        Ask k = {out + 8000, 5000, out + 8000 + (uint64_t)at[i].from, z, 0, 0, 0, i % 2};
        CHECK(ask(&k, at[i].by, "an input near its output") == 5000 && !memcmp(mem(out + 8000), raw, 5000), "input at %lld", (long long)at[i].from);
    }
    // nothing to read, nowhere to write
    Ask none = {out, 0, in, pack(in, raw, 0, 0, 3), 0, 0, 0, 1};
    CHECK(ask(&none, HOST, "an empty frame") == 0, "an empty frame");
    none.out = 0;
    CHECK(ask(&none, HOST, "an empty frame to nowhere") == 0, "an empty frame to nowhere");
    // a large input gives the core up, a small one keeps it; the kernel hears of a request that came meanwhile
    for (int large = 0; large < 2; large++)
        for (int wanted = 0; wanted < 2; wanted++) {
            fill(raw, sizeof raw, 11);
            for (size_t i = 0; large && i < sizeof raw; i += 3) raw[i] = (uint8_t)(i * i >> 7);
            Ask k = {out, sizeof raw, in, pack(in, raw, sizeof raw, 0, 1), 0, 0, 0, 0};
            if (!large) k.room = 5000, k.size = pack(in, raw, 5000, 0, 3);
            CHECK((k.size >= 65536) == large, "%zu bytes", (size_t)k.size);
            away = back = left = 0, me.preempt = wanted;
            ask(&k, HOST, "a large or a small input");
            CHECK(away == large && back == large && left == wanted && !me.depth, "large %d: away %d back %d left %d", large, away, back, left);
        }
    for (size_t want = 65535, n = 65500; want < 65537; want++) {
        uint64_t s = 3;
        for (size_t i = 0; i < 66000; i++) raw[i] = (uint8_t)t_rand(&s);
        Ask k = {out, 66000, in, 0, 0, 0, 0, 0};
        while ((k.size = pack(in, raw, n, 0, 1)) != want && n < 66000) n++;
        away = 0, CHECK(ask(&k, HOST, "about the limit") == n && k.size == want, "%zu bytes", (size_t)k.size);
        CHECK(away == (want >= 65536), "%zu bytes: away %d", want, away);
    }
    // addresses and sizes outside the game's memory
    size_t e = pack(in, raw, 0, 0, 3);
    memcpy(mem(END - e), mem(in), e);
    Ask wild = {0, 0, END - e, UINT64_MAX - 5000, 0, 0, 0, 0};
    ask(&wild, GAME, "an input over the end of all addresses");
    wild = (Ask){0, 0, UINT64_MAX - 5000, 100, 0, 0, 0, 0}, ask(&wild, GAME, "an input at no address");
    e = pack(in, raw, 100, 0, 3);
    wild = (Ask){0, 100, in, e, 0, 0, 0, 0}, ask(&wild, GAME, "an output at 0");
    wild = (Ask){out, UINT64_MAX - (2 << 20), in, e, 0, 0, 0, 0}, ask(&wild, GAME, "an output over the end of all addresses");
    me.preempt = 0;
    kern_host_track = 0, left = 0, me.preempt = 1;
    Ask k = {out, 5000, in, pack(in, raw, 5000, 0, 3), 0, 0, 0, 0};
    ask(&k, HOST, "depths not counted"), CHECK(!left && !me.depth, "counted");
    kern_host_track = 1, me.preempt = 0;
    // a sound bank
    memcpy(raw, "BARS", 4);
    k.size = pack(in + 0x37, raw, 5000, 0, 3), k.in = in + 0x37, scanned = 0;
    ask(&k, HOST, "a sound bank"), CHECK(scanned == 5000 && category == 0x37, "%d bytes scanned as %d", scanned, category);
    scanned = 0, raw[0] = 'b', k.size = pack(in + 0x37, raw, 5000, 0, 3), ask(&k, HOST, "none"), CHECK(!scanned, "scanned");
    rt_game_version = 121, k.size = 3, ask(&k, GAME, "1.2.1"), k.short_form = 1, ask(&k, GAME, "1.2.1"), rt_game_version = 143;
}

// TOTK_ZSTD_CHECK=1: the game's decoder answers, and the log names a difference.
static int checking(void) {
    static uint8_t raw[5000];
    uint64_t in = BASE, out = BASE + (1 << 20);
    fill(raw, sizeof raw, 5);
    Ask k = {out, 5000, in, pack(in, raw, 5000, 0, 3), 0, 0, 0, 0};
    memset(mem(out), 0, 5000);
    CHECK(ask(&k, GAME, "checked") == 5000 && !memcmp(mem(out), raw, 5000) && !strstr(t_log, "MISMATCH"), "%s", t_log);
    broken = 1, ask(&k, GAME, "checked"), broken = 0;
    CHECK(strstr(t_log, "MISMATCH") && memcmp(mem(out), raw, 5000), "%s", t_log);
    *t_log = 0, k.room = 4999, CHECK(ask(&k, GAME, "checked") == (uint64_t)-77 && !strstr(t_log, "MISMATCH") && strstr(t_log, "zstd check"), "%s", t_log);
    return t_result("the game's zstd calls, checked");
}

int main(int argc, char **argv) {
    (void)argv;
    memory();
    rt_game_version = 143, kern_host_track = 1, check_on = argc > 1;
    if (check_on) return checking();
    for (int i = 0; i < SHARED; i++) put_dict(dict_at(i), 500 + (uint64_t)i * 7000, 40 + (uint64_t)i);
    Part part[THREADS];
    PlatThread *t[THREADS];
    for (int i = 0; i < THREADS; i++) part[i] = (Part){BASE + ((uint64_t)i << 22), 77 + (uint64_t)i}, t[i] = plat_thread_new(random_calls, &part[i], "zstd");
    for (int i = 0; i < THREADS; i++) plat_thread_join(t[i]);
    CHECK(away == back, "away %d, back %d", away, back);
    CHECK(!strstr(t_log, "dictionary 6:"), "a dictionary was made twice");
    uint64_t calls, bytes, ns;
    ov_zstd_totals(&calls, &bytes, &ns);
    CHECK(calls == THREADS * (260 + SHARED) && bytes > 6 << 20 && ns, "%llu calls, %llu bytes", (unsigned long long)calls, (unsigned long long)bytes);
    places(), dictionaries();
    char exe[1000], line[1100];
    plat_exe_path(exe, sizeof exe), snprintf(line, sizeof line, *exe == '/' ? "\"%s\" check" : "\"\"%s\" check\"", exe);
    fflush(stdout), CHECK(!system(line), "the check mode");
    return t_result("the game's zstd calls");
}
