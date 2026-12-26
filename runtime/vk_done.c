#include "vk_done.h"

#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "platform/platform.h"
#include "vk.h"

enum { FEW = 16, SEEN = 64, FAR = 1 << 20 };
#define SLICE 100000000ull              // so often the thread looks whether it is to stop
#define NO_END (1ull << 62)

typedef struct { uint64_t value; void (*fn)(void *); void *arg; int frees; } Job;
typedef struct { Job *job; int n, room; } Jobs;
typedef struct { Jobs told, freed; } Due;       // told: what others wait for

static PlatMutex lock = PLAT_MUTEX_INIT;
static PlatCond work = PLAT_COND_INIT, over = PLAT_COND_INIT;
static PlatThread *thread;
static DoneFrom from;
static int stop, waiting;
static uint64_t issued, done, reached;  // written under the lock, read without. reached: done, but for what is to be told
static uint64_t reserved;
static Due *due;                        // of value v: due[v % span], for the values done + 1 to done + span
static uint64_t span;
static Due past;                        // of values that are done
static struct { uint64_t value, ns; } seen[SEEN];       // when the GPU was seen past it
static uint64_t since, since_value, progress;   // the thread waits for a value since; the last time a wait brought one

#define GET(x) __atomic_load_n(&(x), __ATOMIC_ACQUIRE)
#define SET(x, v) __atomic_store_n(&(x), v, __ATOMIC_RELEASE)

uint64_t vk_sync_fence_reached(void) { return GET(reached); }
uint64_t vk_sync_fence_done(void) { return GET(done); }
uint64_t vk_sync_issued(void) { return GET(issued); }

// ---- jobs
static void jobs_add(Jobs *l, Job j) {
    if (l->n == l->room) {
        l->job = realloc(l->job, sizeof j * (size_t)(l->room = l->room ? l->room * 2 : 32));
        if (!l->job) rt_fatal("vk: out of memory for completion callbacks");
    }
    l->job[l->n++] = j;
}

static Jobs *of(uint64_t value, int frees) {    // lock. NULL: there never was one
    Due *d = value <= done ? &past : value - done <= span ? &due[value % span] : NULL;
    return !d ? NULL : frees ? &d->freed : &d->told;
}

static void put(Job j) {                // lock
    uint64_t ahead = j.value > done ? j.value - done : 0, was = span;
    if (ahead > FAR) rt_fatal("vk: a completion callback for value %llu, and only %llu are done", (unsigned long long)j.value, (unsigned long long)done);
    if (ahead > span) {
        while (span < ahead) span = span ? span * 2 : 16;
        Due *wide = calloc(span, sizeof *wide);
        if (!wide) rt_fatal("vk: out of memory for completion callbacks");
        for (uint64_t v = done + 1; v <= done + was; v++) wide[v % span] = due[v % was];
        free(due);
        due = wide;
    }
    jobs_add(of(j.value, j.frees), j);
    if (!ahead) plat_cond_broadcast(&work);         // later ones are due through their submission, which wakes the thread
}

static _Thread_local VkDeferred *aside;
void vk_completion_defer(VkDeferred *d) { aside = d; }

static void add(Job j) {
    if (aside) {
        Jobs l = {aside->items, aside->n, aside->cap};
        jobs_add(&l, j);
        aside->items = l.job, aside->n = l.n, aside->cap = l.room;
        return;
    }
    plat_mutex_lock(&lock);
    put(j);
    plat_mutex_unlock(&lock);
}
void vk_completion_add(uint64_t value, void (*fn)(void *), void *arg) { add((Job){value, fn, arg, 0}); }
void vk_completion_add_free(uint64_t value, void (*fn)(void *), void *arg) { add((Job){value, fn, arg, 1}); }

void vk_completion_flush(VkDeferred *d) {
    if (!d->n) return;
    plat_mutex_lock(&lock);
    for (int i = 0; i < d->n; i++) put(((Job *)d->items)[i]);
    plat_mutex_unlock(&lock);
    d->n = 0;
}

// ---- the thread
static void run(uint64_t value, int frees) {    // lock, given up meanwhile. Also what is added while it runs
    static Jobs mine;
    for (Jobs *l; (l = of(value, frees)) && l->n;) {        // asked again: a job may add jobs, and that move the lists
        Jobs all = *l;
        *l = mine, l->n = 0;            // the lists' memory goes round
        plat_mutex_unlock(&lock);
        uint64_t t = plat_now_ns();
        for (int i = 0; i < all.n; i++) all.job[i].fn(all.job[i].arg);
        vk_wait_note(frees ? VKW_COLLECT : VKW_CB, plat_now_ns() - t);
        plat_mutex_lock(&lock);
        mine = all;
    }
}

static void watch(void *arg) {
    int more = 0;                       // to destroy
    (void)arg;
    plat_mutex_lock(&lock);
    for (;;) {
        while (!stop && done == issued && !past.told.n && !past.freed.n && !more) plat_cond_wait(&work, &lock);
        if (stop) break;
        uint64_t now = done, t = 0, first = done;
        if (issued > done) {
            uint64_t next = done + 1;
            if (since_value != next) SET(since, plat_now_ns()), SET(since_value, next);
            plat_mutex_unlock(&lock);
            now = from.reach(next, more ? 0 : SLICE);
            t = plat_now_ns();
            plat_mutex_lock(&lock);
            if (now > issued) now = issued;     // of a submission that has not told yet
        }
        if (now > done) {
            for (uint64_t v = now - done > SEEN ? now - SEEN : done; v++ < now;) seen[v % SEEN].value = v, seen[v % SEEN].ns = t;
            SET(progress, t), SET(reached, now);
        }
        run(done, 0);
        for (uint64_t v = done + 1; v <= now; v++) {
            run(v, 0);
            Jobs *f = of(v, 1);
            for (int i = 0; f && i < f->n; i++) jobs_add(&past.freed, f->job[i]);
            if (f) f->n = 0;
            SET(done, v);
            if (waiting) plat_cond_broadcast(&over);
        }
        if (done > first) vk_wait_note(VKW_PUBLISH, plat_now_ns() - t);
        if (done == first && !more && !past.freed.n) continue;
        run(done, 1);
        plat_mutex_unlock(&lock);
        t = plat_now_ns();
        more = from.reap(FEW);
        vk_wait_note(VKW_COLLECT, plat_now_ns() - t);
        plat_mutex_lock(&lock);
    }
    plat_mutex_unlock(&lock);
}

void done_start(uint64_t now, const DoneFrom *f) {
    plat_mutex_lock(&lock);
    from = *f, stop = 0;
    SET(done, now), SET(issued, now), SET(reached, now);
    plat_mutex_unlock(&lock);
    thread = plat_thread_new(watch, NULL, "vk completion");
    if (!thread) rt_fatal("vk: cannot start the completion thread");
}

void done_stop(void) {
    plat_mutex_lock(&lock);
    stop = 1;
    plat_cond_broadcast(&work);
    plat_mutex_unlock(&lock);
    plat_thread_join(thread);
    plat_mutex_lock(&lock);
    past.told.n = past.freed.n = 0;
    for (uint64_t i = 0; i < span; i++) due[i].told.n = due[i].freed.n = 0;
    plat_mutex_unlock(&lock);
}

// ---- submissions and waits
void done_issue(uint64_t value) {
    plat_mutex_lock(&lock);
    SET(issued, value);
    plat_cond_broadcast(&work);
    plat_mutex_unlock(&lock);
}

uint64_t done_reserve(void) {
    plat_mutex_lock(&lock);
    if (reserved < issued) reserved = issued;
    uint64_t value = ++reserved;
    plat_mutex_unlock(&lock);
    return value;
}

int done_wait(uint64_t value, uint64_t ns) {
    if (GET(done) >= value) return 1;
    uint64_t t0 = plat_now_ns(), at = 0;
    plat_mutex_lock(&lock);
    int known = value <= issued || value <= reserved;
    waiting++;
    while (known && done < value) {
        if (ns >= NO_END) { plat_cond_wait(&over, &lock); continue; }
        uint64_t gone = plat_now_ns() - t0;
        if (gone >= ns) break;
        plat_cond_wait_ns(&over, &lock, ns - gone);
    }
    waiting--;
    int ok = done >= value;
    if (seen[value % SEEN].value == value) at = seen[value % SEEN].ns;
    plat_mutex_unlock(&lock);
    if (ok) {                           // how much of the wait was ours, not the GPU's
        uint64_t t = plat_now_ns();
        if (at && at < t0) at = t0;
        vk_wait_note(VKW_LATE, at && t > at ? t - at : 0);
    }
    return ok;
}

// For the report of a lost device: some 2 s without progress are Windows' limit for the GPU, hardly any is a fault that
// the GPU raised by itself.
void vk_sync_stall_log(void) {
    uint64_t now = plat_now_ns(), d = GET(done), i = GET(issued), v = GET(since_value), s = GET(since), p = GET(progress);
    double ago = p ? (double)(now - p) / 1e6 : -1;
    if (i > d && v == d + 1)
        rt_log("vk: stall: the GPU works on value %llu for %.0f ms now (submitted: up to %llu); it was last past one, %llu, %.0f ms ago", (unsigned long long)v,
               (double)(now - s) / 1e6, (unsigned long long)i, (unsigned long long)GET(reached), ago);
    else
        rt_log("vk: stall: no submission is open (done %llu of %llu); the GPU was last past one %.0f ms ago", (unsigned long long)d, (unsigned long long)i, ago);
}
