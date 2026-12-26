// The game's zstd decoder, answered by the host's libzstd (guest_zstd.h). Most files of the RomFS are zstd frames, and
// decoding them in lifted code takes several times as long.
//
// The game must not be able to tell. So its own decoder still answers whenever the two could differ:
//   - a call the host cannot decode: the game's version may take the frame, and an error has to be its own code;
//   - an input inside its own output: what comes out depends on how writes overtake reads, and a failed attempt would leave
//     the other decoder a spoilt input;
//   - a dictionary that is not one, or one too many.
//
// TOTK_ZSTD_CHECK=1 decodes with both, gives the game its own decoder's result and logs where they differ.
#include "guest_zstd.h"

#include <stdlib.h>
#include <string.h>

#define ZSTD_STATIC_LINKING_ONLY   // ZSTD_createDDict_byReference
#include <zstd.h>

#include "audio_cat.h"
#include "cfg.h"
#include "host.h"
#include "loadtime.h"
#include "platform/platform.h"

typedef struct { uint64_t out, room, in, size, dict, dict_size, ddict; } Call;

static void *at(uint64_t a) { return (void *)(uintptr_t)a; }
static int in_reach(uint64_t a, uint64_t n) { return a < RT_ADDRESS_LIMIT && n <= RT_ADDRESS_LIMIT - a; }

// ---- dictionaries
// Each one the game uses is copied once and kept: the game may free its own, and another thread may be decoding with ours.
// The list only grows, so finding one takes no lock; the count is raised when the new one is complete.
enum { DICTIONARIES = 32, DICTIONARY_MAX = 64 << 20 };
typedef struct { uint64_t content, size; uint8_t *copy; ZSTD_DDict *dict; } Dictionary;
static struct { PlatMutex adding; int n, full; Dictionary at[DICTIONARIES]; } known = {.adding = PLAT_MUTEX_INIT};

// Whether the game's memory still holds what was copied from there: an address is used again for another dictionary. Parts
// of it are enough, because two dictionaries differ all over; comparing all of it would cost more than most decodes.
static int still_there(const Dictionary *d) {
    enum { PARTS = 8, PART = 64 };
    const uint8_t *now = at(d->content);
    if (d->size <= PARTS * PART) return !memcmp(now, d->copy, d->size);
    uint64_t step = (d->size - PART) / (PARTS - 1);
    for (uint64_t i = 0; i < PARTS - 1; i++) if (memcmp(now + i * step, d->copy + i * step, PART)) return 0;
    return !memcmp(now + d->size - PART, d->copy + d->size - PART, PART);
}

static const ZSTD_DDict *find(uint64_t content, uint64_t size) {
    for (int i = __atomic_load_n(&known.n, __ATOMIC_ACQUIRE) - 1; i >= 0; i--) {
        const Dictionary *d = &known.at[i];
        if (d->content == content && d->size == size && still_there(d)) return d->dict;
    }
    return NULL;
}

static const ZSTD_DDict *add(uint64_t content, uint64_t size) {
    Dictionary d = {content, size, malloc((size_t)size), NULL};
    if (d.copy) memcpy(d.copy, at(content), (size_t)size);
    if (d.copy) d.dict = ZSTD_createDDict_byReference(d.copy, (size_t)size);
    if (!d.dict) {
        free(d.copy);
        return NULL;
    }
    int n = known.n;
    known.at[n] = d;
    __atomic_store_n(&known.n, n + 1, __ATOMIC_RELEASE);
    rt_log("zstd: dictionary %d: %llu bytes at %#llx, id %u", n, (unsigned long long)size, (unsigned long long)content,
           ZSTD_getDictID_fromDDict(d.dict));
    return d.dict;
}

// The host's dictionary for size bytes of the game's at content; NULL when they cannot be one.
static const ZSTD_DDict *dictionary(uint64_t content, uint64_t size) {
    if (!content || !size || size > DICTIONARY_MAX || !in_reach(content, size) || !mem_guest_readable(content, size)) return NULL;
    const ZSTD_DDict *d = find(content, size);
    if (d) return d;
    plat_mutex_lock(&known.adding);
    d = find(content, size);   // another thread may have been first
    if (!d && known.n < DICTIONARIES) {
        d = add(content, size);
    } else if (!d && !known.full) {
        known.full = 1;
        rt_log("zstd: more than %d dictionaries; the game decodes with the others itself", DICTIONARIES);
    }
    plat_mutex_unlock(&known.adding);
    return d;
}

// ---- decoding
// 0 when the host does not take the call; else its result, which may be a zstd error.
static int decode(const Call *k, void *out, size_t *result) {
    static __thread ZSTD_DCtx *context;
    const ZSTD_DDict *with = NULL;
    if (!k->in || !in_reach(k->in, k->size) || (k->room && !out)) return 0;
    if (k->ddict) {
        uint64_t head[3];   // the game's ZSTD_DDict begins with its buffer, the content and the content's size
        if (!in_reach(k->ddict, sizeof head) || !mem_guest_readable(k->ddict, sizeof head)) return 0;
        memcpy(head, at(k->ddict), sizeof head);
        if (!(with = dictionary(head[1], head[2]))) return 0;
    } else if (k->dict && k->dict_size && !(with = dictionary(k->dict, k->dict_size))) {
        return 0;
    }
    if (!context && !(context = ZSTD_createDCtx())) return 0;
    *result = with ? ZSTD_decompress_usingDDict(context, out, (size_t)k->room, at(k->in), (size_t)k->size, with)
                   : ZSTD_decompressDCtx(context, out, (size_t)k->room, at(k->in), (size_t)k->size);
    return 1;
}

// ---- what the port knows of the calls: the loading times (loadtime.h) and the log
static struct { uint64_t calls, in, out, ns, left, away; } sum;
#define ADD(field, v) __atomic_add_fetch(&sum.field, (v), __ATOMIC_RELAXED)

void ov_zstd_totals(uint64_t *calls, uint64_t *out, uint64_t *ns) {
    *calls = __atomic_load_n(&sum.calls, __ATOMIC_RELAXED);
    *out = __atomic_load_n(&sum.out, __ATOMIC_RELAXED);
    *ns = __atomic_load_n(&sum.ns, __ATOMIC_RELAXED);
}

static void done(uint64_t in, uint64_t out, uint64_t ns) {
    uint64_t n = ADD(calls, 1);
    uint64_t all_in = ADD(in, in), all_out = ADD(out, out), all_ns = ADD(ns, ns);
    if (n == 1 || n % 16384 == 0)
        rt_log("zstd: %llu calls, %.1f MiB to %.1f MiB in %.0f ms; %llu left to the game's decoder, %llu with the core given up",
               (unsigned long long)n, (double)all_in / 1048576, (double)all_out / 1048576, (double)all_ns / 1e6,
               (unsigned long long)__atomic_load_n(&sum.left, __ATOMIC_RELAXED),
               (unsigned long long)__atomic_load_n(&sum.away, __ATOMIC_RELAXED));
}

static int few(int *n, int most) { return __atomic_fetch_add(n, 1, __ATOMIC_RELAXED) < most; }
static const char *why(int taken, size_t result) { return taken ? ZSTD_getErrorName(result) : "not a call the host can take"; }

// ---- one call
enum { AWAY = 64 << 10 };   // an input from this size on: the game's other threads run on this core meanwhile

static int decode_away(Cpu *c, const Call *k, void *out, size_t *result) {
    // Counted as a host call (host.h kern_host_track): the kernel must not take this thread for one that runs game code.
    int *depth = kern_host_track && c->thread ? kern_host_depth(c->thread) : NULL;
    if (depth) __atomic_store_n(depth, *depth + 1, __ATOMIC_RELAXED);
    int away = k->size >= AWAY ? kern_core_away() : 0;
    if (away) ADD(away, 1);
    int taken = decode(k, out, result);
    kern_core_back(&away);
    if (depth) {
        int left = *depth - 1;
        __atomic_store_n(depth, left, __ATOMIC_RELAXED);
        if (!left && kern_preempt_pending(c->thread)) kern_host_left(c->thread);
    }
    return taken;
}

static uint64_t by_the_game(Cpu *c, uint64_t original, int args, const uint64_t x[8]) {
    return rt_call(c, original, args, x[0], x[1], x[2], x[3], x[4], x[5], x[6], x[7]);
}

static void check(Cpu *c, const Call *k, uint64_t original, int args, const uint64_t x[8]) {
    static int refused, wrong;
    void *mine = malloc(k->room ? (size_t)k->room : 1);
    size_t result = 0;
    int taken = mine && decode_away(c, k, mine, &result);
    uint64_t theirs = by_the_game(c, original, args, x);
    int good = taken && !ZSTD_isError(result);
    if (!good && few(&refused, 6))
        rt_log("zstd check: %llu bytes at %#llx: %s; the game's decoder says %lld", (unsigned long long)k->size,
               (unsigned long long)k->in, why(taken, result), (long long)theirs);
    if (good && (theirs != result || memcmp(mine, at(k->out), result)) && few(&wrong, 8))
        rt_log("zstd check: MISMATCH: %llu bytes at %#llx into %#llx (room %llu, dictionary %#llx/%llu, ddict %#llx, called from "
               "%#llx): the host gives %llu bytes, the game's decoder %lld%s", (unsigned long long)k->size,
               (unsigned long long)k->in, (unsigned long long)k->out, (unsigned long long)k->room, (unsigned long long)k->dict,
               (unsigned long long)k->dict_size, (unsigned long long)k->ddict, (unsigned long long)c->x[30],
               (unsigned long long)result, (long long)theirs, theirs == result ? " with other contents" : "");
    free(mine);
    done(k->size, good ? result : 0, 0);
}

// The input starts inside the output, or the output inside the input. Differences below 0 are huge, so no sum can wrap.
static int overlaps(const Call *k) { return k->room && k->size && (k->in - k->out < k->room || k->out - k->in < k->size); }

void guest_zstd_call(Cpu *c, uint64_t original, int args) {
    static int refused, checking = -1;
    uint64_t x[8];
    memcpy(x, c->x, sizeof x);
    Call k = {.out = x[1], .room = x[2], .in = x[3], .size = x[4]};
    if (args == ZSTD_ARGS_DDICT) k.ddict = x[5];
    else k.dict = x[5], k.dict_size = x[6], k.ddict = x[7];
    if (checking < 0) checking = cfg_bool("TOTK_ZSTD_CHECK");
    if (overlaps(&k)) {
        ADD(left, 1);
        by_the_game(c, original, args, x);
        return;
    }
    if (checking) {
        check(c, &k, original, args, x);
        return;
    }
    uint64_t t0 = kern_now_ns();
    size_t result = 0;
    int taken = in_reach(k.out, k.room) && decode_away(c, &k, at(k.out), &result);
    if (!taken || ZSTD_isError(result)) {
        ADD(left, 1);
        if (few(&refused, 8))
            rt_log("zstd: %llu bytes at %#llx go to the game's decoder: %s", (unsigned long long)k.size,
                   (unsigned long long)k.in, why(taken, result));
        by_the_game(c, original, args, x);
        return;
    }
    c->x[0] = result;
    done(k.size, result, kern_now_ns() - t0);
    // The volumes of music, effects and voices (audio_cat.c) need to know what each sound bank is for; the read of the
    // compressed file marked its bytes.
    if (result >= 16 && !memcmp(at(k.out), "BARS", 4)) audio_cat_scan_bars(k.out, result, audio_cat_lookup(k.in));
}
