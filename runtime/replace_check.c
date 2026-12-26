// TOTK_REPLACE_CHECK: a replaced function's lifted version and ours on the same input, call by call, compared. Only in
// builds whose lift had --replace-check (tools/build_game.py leaves this file out of the others).
//
// One call, on the thread that makes it:
//   1. The lifted function runs, as copies (recomp/replace.py checked_copy) compiled so that every store first calls one
//      of the __asan_store functions below, which keeps the old bytes. When it does something that cannot be done twice
//      (a system call, a lock, a function without a copy), the check ends there: what ran so far was the real call, so it
//      simply goes on, and the call counts as skipped.
//   2. Its writes are taken back, the registers too, and ours runs. Its stores call the same functions.
//   3. Result registers, the registers a function must preserve, and every byte either of them wrote are compared.
//   4. On a difference the lifted function runs once more: when it then disagrees with its own first run, the input
//      changed under it (another thread), and the call counts as unstable, not as different.
//   5. The game goes on with the first run's registers and writes, whatever ours did.
// So ours never decides anything here, and a call that is not compared costs the game nothing but time.
//
// Taking writes back is invisible to other threads as long as the function has what it writes to itself for the time of
// the call. A function without locks, atomics and barriers has that in a program without data races, and one with them is
// not checked. docs/native-functions.md says what the check does not show.
//
// The store functions are those of clang's AddressSanitizer in its call mode (tools/native_build.py CHECKED_FLAGS); its runtime is
// not linked. They cover plain, vector and masked stores and memcpy, memmove and memset.
#include <stdio.h>
#include <stdlib.h>

#include "cfg.h"
#include "host.h"
#include "platform/platform.h"
#include "replace.h"

#define DEAD_STACK (1u << 20)      // below SP at the call: frames that are gone at the return, never compared
#define MAX_WORDS (4u << 20)       // written 8-byte words per run
#define MAX_LOGGED 12              // differences logged per function

typedef struct { uint64_t addr, old, now; uint8_t mask; } Word;   // mask: the bytes written
typedef struct Log {
    Word *w;
    uint32_t n, cap, slots;        // slots: a power of two
    uint32_t *slot;                // index + 1 into w
    struct Log *next;
} Log;

enum { LIFTED, OURS, AGAIN };
typedef struct {
    Cpu *c;
    Log *log;                      // NULL: the check ended in step 1 and the call goes on as a plain one
    int mode;
    uintptr_t frame;               // host stack between here and a store is that of the functions that run
    const char *why;               // why a run could not go on
    int foreign;                   // because of a call the check cannot follow, which says nothing about ours
    char text[160];
    PlatJmp out;                   // OURS and AGAIN leave through it
} Check;

static __thread Check *tls;        // the check whose run is on this host thread; NULL while other game code runs
// A fiber may go on on another host thread after the game code a check ended in, so no function keeps &tls over a call.
__attribute__((noinline)) static Check *current(void) { return tls; }
__attribute__((noinline)) static void set_current(Check *k) { tls = k; }

static const RtReplace *R;
static int nr;
static const RtReplaceCopy *copies;
static const RtReplaceMissing *missing;
static int ncopies, nmissing;
static unsigned every = 1;
typedef struct { RtReplaceStats s; uint32_t logged; const char *reasons[4]; uint32_t broken; } State;
static State *S;

// ---- write logs
static PlatMutex pool_lock = PLAT_MUTEX_INIT;
static Log *pool;

static Log *log_take(void) {
    plat_mutex_lock(&pool_lock);
    Log *l = pool;
    if (l) pool = l->next;
    plat_mutex_unlock(&pool_lock);
    if (l) return l;
    l = calloc(1, sizeof *l);
    if (l) {
        l->cap = 1024, l->slots = 4096;
        l->w = malloc(l->cap * sizeof *l->w);
        l->slot = calloc(l->slots, sizeof *l->slot);
    }
    if (!l || !l->w || !l->slot) rt_fatal("replace check: out of memory");
    return l;
}

static uint32_t home(const Log *l, uint64_t a) { return (uint32_t)((a >> 3) * 0x9E3779B97F4A7C15ull >> 40) & (l->slots - 1); }

static void log_clear(Log *l) {
    if (l->n > l->slots / 16) memset(l->slot, 0, l->slots * sizeof *l->slot);
    else
        for (uint32_t i = 0; i < l->n; i++)   // each word's run of slots, up to the first free one
            for (uint32_t h = home(l, l->w[i].addr); l->slot[h]; h = (h + 1) & (l->slots - 1)) l->slot[h] = 0;
    l->n = 0;
}

static void log_give(Log *l) {
    log_clear(l);
    plat_mutex_lock(&pool_lock);
    l->next = pool;
    pool = l;
    plat_mutex_unlock(&pool_lock);
}

static Word *log_find(const Log *l, uint64_t a) {
    for (uint32_t h = home(l, a); l->slot[h]; h = (h + 1) & (l->slots - 1))
        if (l->w[l->slot[h] - 1].addr == a) return &l->w[l->slot[h] - 1];
    return NULL;
}

static void log_grow(Log *l) {
    if (l->n == l->cap) {
        l->cap *= 2;
        l->w = realloc(l->w, l->cap * sizeof *l->w);
    }
    if (l->n * 2 >= l->slots) {
        free(l->slot);
        l->slots *= 4;
        l->slot = calloc(l->slots, sizeof *l->slot);
        if (l->slot)
            for (uint32_t i = 0; i < l->n; i++) {
                uint32_t h = home(l, l->w[i].addr);
                while (l->slot[h]) h = (h + 1) & (l->slots - 1);
                l->slot[h] = i + 1;
            }
    }
    if (!l->w || !l->slot) rt_fatal("replace check: out of memory");
}

// A word of which only some bytes belong to the function: read and written byte by byte, so a neighbour's store is kept
static uint64_t load_word(uint64_t a, uint8_t mask) {
    if (mask == 0xFF) return LD64(a);
    uint64_t v = 0;
    for (int i = 0; i < 8; i++)
        if (mask >> i & 1) v |= (uint64_t)LD8(a + i) << (8 * i);
    return v;
}
static void store_word(uint64_t a, uint64_t v, uint8_t mask) {
    if (mask == 0xFF) ST64(a, v);
    else
        for (int i = 0; i < 8; i++)
            if (mask >> i & 1) ST8(a + i, v >> (8 * i));
}
static uint64_t bytes_of(uint8_t mask) {   // 0xFF in every byte whose bit is set
    uint64_t v = 0;
    for (int i = 0; i < 8; i++)
        if (mask >> i & 1) v |= 0xFFull << (8 * i);
    return v;
}

// The bytes the function left, then memory as it was before it
static void log_undo(Log *l) {
    for (uint32_t i = 0; i < l->n; i++) {
        Word *w = &l->w[i];
        w->now = load_word(w->addr, w->mask);
        store_word(w->addr, w->old, w->mask);
    }
}
static void log_redo(const Log *l) {
    for (uint32_t i = 0; i < l->n; i++) store_word(l->w[i].addr, l->w[i].now, l->w[i].mask);
}

// ---- ends of a run
// A run after the first cannot go on: back to where it started.
_Noreturn static void leave(Check *k, const char *why) {
    k->why = why;
    plat_jmp_go(&k->out);
}

// The first run cannot be taken back any more: it goes on as the plain call it is.
static void abandon(Check *k, const char *why) {
    k->why = why;
    Log *l = k->log;
    k->log = NULL;
    set_current(NULL);
    log_give(l);
}

static int guest_memory(uint64_t a, uint64_t n) {
    const RtGuestLayout *m = mem_layout();
    const RtRange *r[] = {&m->stack, &m->heap, &m->alias, &m->kernel};
    for (int i = 0; i < 4; i++)
        if (a - r[i]->base < r[i]->size && n <= r[i]->size - (a - r[i]->base)) return 1;
    for (int i = 0; i < ldr_count(); i++) {
        const RtLoaded *l = ldr_module(i);
        if (a - l->base < l->size && n <= l->size - (a - l->base)) return a - l->base >= l->data_off;
    }
    return 0;
}

// ---- stores (called before each)
__attribute__((noinline)) static void note(Check *k, uint64_t a, uint64_t n) {
    if (!k->log || !n) return;
    if (k->mode == OURS && (!guest_memory(a, n) || !mem_guest_readable(a, n))) {
        snprintf(k->text, sizeof k->text, "it writes %llu bytes at %#llx, which is no memory of the game's",
                 (unsigned long long)n, (unsigned long long)a);
        leave(k, k->text);
    }
    Log *l = k->log;
    for (uint64_t at = a & ~7ull; at < a + n; at += 8) {
        unsigned lo = at < a ? (unsigned)(a - at) : 0, hi = a + n - at < 8 ? (unsigned)(a + n - at) : 8;
        uint8_t mask = (uint8_t)((0xFFu << lo) & (0xFFu >> (8 - hi)));
        uint32_t h = home(l, at);
        while (l->slot[h] && l->w[l->slot[h] - 1].addr != at) h = (h + 1) & (l->slots - 1);
        if (l->slot[h]) {
            Word *w = &l->w[l->slot[h] - 1];
            uint8_t more = mask & (uint8_t)~w->mask;
            if (more) w->old |= load_word(at, more), w->mask |= more;
            continue;
        }
        if (l->n == MAX_WORDS) {
            if (k->mode == LIFTED) {
                abandon(k, "it writes more than the check keeps");
                return;
            }
            leave(k, "it writes far more than the lifted function");
        }
        l->w[l->n] = (Word){at, load_word(at, mask), 0, mask};
        l->slot[h] = ++l->n;
        if (l->n == l->cap || l->n * 2 >= l->slots) log_grow(l);
    }
}

// Not the game's memory: the Cpu, and the host stack of the functions that run (locals)
#define STORE(a, n)                                                                                       \
    do {                                                                                                  \
        Check *k = current();                                                                             \
        uintptr_t p = (uintptr_t)(a);                                                                     \
        if (!k || p - (uintptr_t)k->c < sizeof(Cpu)) break;                                               \
        if (p < k->frame && p >= (uintptr_t)__builtin_frame_address(0)) break;                            \
        note(k, p, n);                                                                                    \
    } while (0)

#define STORE_FN(n) void __asan_store##n(uintptr_t a); void __asan_store##n(uintptr_t a) { STORE(a, n); }
STORE_FN(1) STORE_FN(2) STORE_FN(4) STORE_FN(8) STORE_FN(16)
void __asan_storeN(uintptr_t a, size_t n);
void __asan_storeN(uintptr_t a, size_t n) { STORE(a, n); }
void *__asan_memcpy(void *d, const void *s, size_t n);
void *__asan_memcpy(void *d, const void *s, size_t n) { STORE(d, n); return memcpy(d, s, n); }
void *__asan_memmove(void *d, const void *s, size_t n);
void *__asan_memmove(void *d, const void *s, size_t n) { STORE(d, n); return memmove(d, s, n); }
void *__asan_memset(void *d, int v, size_t n);
void *__asan_memset(void *d, int v, size_t n) { STORE(d, n); return memset(d, v, n); }
// What the instrumented objects also name
void __asan_init(void);
void __asan_init(void) {}
void __asan_version_mismatch_check_v8(void);
void __asan_version_mismatch_check_v8(void) {}
void __asan_handle_no_return(void);
void __asan_handle_no_return(void) {}
extern uintptr_t __asan_shadow_memory_dynamic_address;
uintptr_t __asan_shadow_memory_dynamic_address;

// ---- calls from the copies and from our function
static LiftedFn copy_at(uint64_t pc) {
    int lo = 0, hi = ncopies;
    while (lo < hi) {
        int m = (lo + hi) / 2;
        if (copies[m].addr < pc) lo = m + 1;
        else hi = m;
    }
    return lo < ncopies && copies[lo].addr == pc ? copies[lo].fn : NULL;
}

static const char *no_copy(Check *k, uint64_t pc) {
    char at[100];
    ldr_describe(pc, at, sizeof at);
    for (int i = 0; i < nmissing; i++)
        if (missing[i].addr == pc) {
            snprintf(k->text, sizeof k->text, "it calls %s, which cannot run twice: %s", at, missing[i].why);
            return k->text;
        }
    snprintf(k->text, sizeof k->text, "it calls %s, which the check has no copy of (calls= adds one)", at);
    return k->text;
}

// The port's own memcpy (nvn_pool.c ov_memcpy), which every module's memcpy goes to: the one host function whose
// writes are known from its arguments. The first run makes the real call, once, with all it does for the renderer; the
// later runs only copy. The call may wait and let other threads run on this host thread, so no check is current then.
__attribute__((noinline)) static int host_memcpy(Check *k, Cpu *c) {
    const char *name = hostfn_name(c->pc);
    if (!name || strcmp(name, "memcpy")) return 0;
    uint64_t dst = c->x[0], src = c->x[1], n = c->x[2];
    STORE(dst, n);
    if (!k->log) return 0;   // more than the check keeps: the check has ended
    if (k->mode == LIFTED) {
        set_current(NULL);
        rt_dispatch(CPUB(c));
        set_current(k);
    } else memmove((void *)(uintptr_t)dst, (const void *)(uintptr_t)src, n);
    return 1;
}

void RT_LIFTED rt_replace_dispatch(CpuB *cb) {
    Cpu *c = rt_cpu(cb);
    Check *k = current();
    if (k && k->c == c && k->log && host_memcpy(k, c)) return;
    if (k && k->c == c && k->log) {
        LiftedFn f = copy_at(c->pc);
        if (f) __attribute__((musttail)) return f(cb);
        if (c->pc == c->x[30] && c->pc != RT_RET_HOST) return;   // a return written as br (dispatch.c dispatch_slow)
        const char *why = no_copy(k, c->pc);
        k->foreign = 1;
        if (k->mode != LIFTED) leave(k, why);
        abandon(k, why);
    }
    __attribute__((musttail)) return rt_dispatch(cb);
}

// ---- one call
static int run(Check *k, int mode, LiftedFn copy, GuestFn ours) {   // the one that is given; 1 when it returned
    k->mode = mode;
    k->why = NULL;
    k->foreign = 0;
    k->log = log_take();
    set_current(k);
    int back = plat_jmp_save(&k->out);
    if (!back && copy) copy(CPUB(k->c));
    else if (!back) ours(k->c);
    if (k->log) set_current(NULL);   // else abandon did, maybe on another host thread
    return !back;
}

// The first difference between the registers a and b leave, as text; 0 for none. entry: at the call.
static int registers_differ(const RtReplace *r, const Cpu *a, const Cpu *b, const Cpu *entry, char *out, size_t size) {
    uint64_t xm = r->shape.xbytes >= 8 ? ~0ull : (1ull << (8 * r->shape.xbytes)) - 1;
    for (int i = 0; i < r->shape.nx; i++)
        if ((a->x[i] ^ b->x[i]) & xm)
            return snprintf(out, size, "result x%d: lifted %#llx, ours %#llx", i, (unsigned long long)(a->x[i] & xm),
                            (unsigned long long)(b->x[i] & xm));
    for (int i = 0; i < r->shape.nv; i++)
        if (memcmp(&a->v[i], &b->v[i], r->shape.vbytes)) {
            uint64_t p[2] = {0}, q[2] = {0};
            memcpy(p, &a->v[i], r->shape.vbytes);
            memcpy(q, &b->v[i], r->shape.vbytes);
            return snprintf(out, size, "result v%d: lifted %#llx:%#llx, ours %#llx:%#llx", i, (unsigned long long)p[1],
                            (unsigned long long)p[0], (unsigned long long)q[1], (unsigned long long)q[0]);
        }
    for (int i = 19; i < 32; i++)
        if (i != 30 && b->x[i] != entry->x[i])
            return snprintf(out, size, "x%d%s is %#llx at the end, %#llx at the call: a function must keep it", i,
                            i == 31 ? " (sp)" : "", (unsigned long long)b->x[i], (unsigned long long)entry->x[i]);
    for (int i = 8; i < 16; i++)
        if ((uint64_t)b->v[i] != (uint64_t)entry->v[i])
            return snprintf(out, size, "d%d is %#llx at the end, %#llx at the call: a function must keep it", i,
                            (unsigned long long)b->v[i], (unsigned long long)entry->v[i]);
    if (b->fpcr != entry->fpcr) return snprintf(out, size, "FPCR changed: a function must keep it");
    return 0;
}

static int compared(const RtReplace *r, uint64_t sp, uint64_t a) {
    return !(a < sp && a >= sp - DEAD_STACK) && !(a >= sp && a < sp + r->shape.stack);
}

// The first byte range two logs of the same start leave different, as text. an, bn: the names of the runs.
static int memory_differs(const RtReplace *r, uint64_t sp, const Log *a, const Log *b, const char *an, const char *bn,
                          char *out, size_t size) {
    uint64_t at = UINT64_MAX, va = 0, vb = 0;
    unsigned count = 0;
    for (int side = 0; side < 2; side++) {
        const Log *l = side ? b : a, *o = side ? a : b;
        for (uint32_t i = 0; i < l->n; i++) {
            const Word *w = &l->w[i], *x = log_find(o, w->addr);
            if (!compared(r, sp, w->addr) || (side && x)) continue;
            // A byte only one of them wrote: the other left the old one, which only the writer's log knows
            uint64_t wm = bytes_of(w->mask), xm = x ? bytes_of(x->mask) : 0;
            uint64_t old = (w->old & wm) | (x ? x->old & xm & ~wm : 0);
            uint64_t p = (w->now & wm) | (old & ~wm), q = ((x ? x->now : 0) & xm) | (old & ~xm);
            if (p == q) continue;
            count++;
            if (w->addr < at) at = w->addr, va = side ? q : p, vb = side ? p : q;
        }
    }
    if (!count) return 0;
    char where[100];
    ldr_describe(at, where, sizeof where);
    return snprintf(out, size, "memory: %u words differ, the first at %s: %s %#018llx, %s %#018llx", count, where, an,
                    (unsigned long long)va, bn, (unsigned long long)vb);
}

static uint64_t bump(uint64_t *n) { return __atomic_add_fetch(n, 1, __ATOMIC_RELAXED); }

static void note_skip(const RtReplace *r, State *s, const char *why) {
    bump(&s->s.skipped);
    for (int i = 0; i < 4; i++) {
        const char *had = __atomic_load_n(&s->reasons[i], __ATOMIC_ACQUIRE);
        if (!had) {
            char *mine = strdup(why);
            if (!mine) return;
            if (__atomic_compare_exchange_n(&s->reasons[i], &had, mine, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
                rt_log("replace check: %s: a call is not compared: %s", r->name, why);
                return;
            }
            free(mine);
        }
        if (!strcmp(had, why)) return;
    }
}

static void check(Cpu *c, int n) {
    const RtReplace *r = &R[n];
    State *s = &S[n];
    uint64_t call = bump(&s->s.calls);
    if (every > 1 && call > 256 && call % every) {   // no check is running here: its copies call no f_<addr>
        r->lifted(CPUB(c));
        return;
    }
    Cpu entry = *c, lifted, ours;
    Check k = {.c = c, .frame = (uintptr_t)__builtin_frame_address(0)};
    LiftedFn copy = copy_at(r->addr);
    if (!copy) rt_fatal("replace check: %s has no copy", r->name);

    run(&k, LIFTED, copy, NULL);
    if (!k.log) {   // abandoned: that was the real call
        note_skip(r, s, k.why);
        return;
    }
    Log *first = k.log, *second = NULL;
    lifted = *c;
    log_undo(first);
    char diff[400] = "", own[200];
    if (!s->broken && registers_differ(&(RtReplace){0}, &entry, &lifted, &entry, own, sizeof own) &&
        !__atomic_exchange_n(&s->broken, 1, __ATOMIC_RELAXED))
        rt_log("replace check: %s: the lifted function does not follow the calling convention, so a C function cannot "
               "replace it: %s", r->name, own);

    *c = entry;
    int returned = run(&k, OURS, NULL, r->ours);
    const char *why = k.why;
    char stopped[sizeof k.text];
    if (why) snprintf(stopped, sizeof stopped, "%s", why), why = stopped;
    second = k.log;
    ours = *c;
    log_undo(second);
    int skipped = 0;
    if (!returned) {
        skipped = k.foreign;
        if (!skipped) snprintf(diff, sizeof diff, "ours was stopped: %s", why);
    } else if (!registers_differ(r, &lifted, &ours, &entry, diff, sizeof diff))
        memory_differs(r, entry.sp, first, second, "lifted", "ours", diff, sizeof diff);

    int unstable = 0;
    if (diff[0]) {
        char again[400];
        *c = entry;
        int ok = run(&k, AGAIN, copy, NULL);
        log_undo(k.log);
        unstable = !ok || registers_differ(r, &lifted, c, &lifted, again, sizeof again) ||
                   memory_differs(r, entry.sp, first, k.log, "first", "again", again, sizeof again);
        log_give(k.log);
    }
    log_redo(first);
    *c = lifted;
    log_give(first);
    log_give(second);

    if (skipped) {
        char text[200];
        snprintf(text, sizeof text, "ours: %s", why);
        note_skip(r, s, text);
        return;
    }
    if (unstable) bump(&s->s.unstable);
    else if (diff[0]) {
        bump(&s->s.different);
        if (__atomic_fetch_add(&s->logged, 1, __ATOMIC_RELAXED) < MAX_LOGGED) {
            char lr[100];
            rt_log("replace check: %s DIFFERS at call %llu: %s; x0-x3 %#llx %#llx %#llx %#llx, called from %s", r->name,
                   (unsigned long long)call, diff, (unsigned long long)entry.x[0], (unsigned long long)entry.x[1],
                   (unsigned long long)entry.x[2], (unsigned long long)entry.x[3], ldr_describe(entry.x[30], lr, sizeof lr));
        }
    }
    uint64_t done = bump(&s->s.compared), p = 1;
    while (p < done) p *= 10;
    if (p == done)   // 1, 10, 100, ...
        rt_log("replace check: %s: %llu calls compared, %llu different, %llu unstable, %llu not compared", r->name,
               (unsigned long long)done, (unsigned long long)s->s.different, (unsigned long long)s->s.unstable,
               (unsigned long long)s->s.skipped);
}

static void start(void) {
    uint8_t *on;
    R = rt_replace_table(&nr, &on);
    copies = rt_replace_copies(&ncopies);
    missing = rt_replace_missing(&nmissing);
    const char *e = cfg_get("TOTK_REPLACE_CHECK_EVERY");
    if (e && atoi(e) > 1) every = (unsigned)atoi(e);
    S = calloc((size_t)nr, sizeof *S);
    if (!S) rt_fatal("replace check: out of memory");
    rt_log("replace check: %d functions replaced, %d lifted copies, %d functions without one", nr, ncopies, nmissing);
}

RtReplaceStats rt_replace_stats(int n) { return S && n >= 0 && n < nr ? S[n].s : (RtReplaceStats){0}; }

__attribute__((constructor)) static void replace_check_register(void) {
    rt_replace_check = check;
    rt_replace_check_start = start;
    rt_replace_call = rt_replace_dispatch;
}
