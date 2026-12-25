// The queue of the replay thread: see vk_replayq.h.
#include "vk_replayq.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "platform/platform.h"
#include "vk.h"

static PlatMutex lock = PLAT_MUTEX_INIT;
static PlatCond moved = PLAT_COND_INIT;    // a job came or is done
static ReplayJob *first, **end = &first;   // the first one is being done; it stays until it is
static uint64_t put, done;                 // jobs
static uint64_t frames_put, frames_done, submits_done, value_done, staged;
static int open_[RQ_KINDS], most[RQ_KINDS];   // not done yet, and the most at once since the last line
static uint64_t staged_most;
static int32_t ranges;                     // teardowns and texels not done yet; read without the lock

typedef struct { uint64_t calls, waits, ns; } Waits;
static Waits lately[RW_N], over_run[RW_N];

static int with_range(int kind) { return kind == RQ_TEARDOWN || kind == RQ_TEXELS; }

static void replay_thread(void *arg) {
    (void)arg;
    perf_replay_thread();
    perf_core_thread(PCORE_REPLAY);
    plat_mutex_lock(&lock);
    for (;;) {
        while (!first) plat_cond_wait(&moved, &lock);
        ReplayJob *j = first;
        plat_mutex_unlock(&lock);
        j->run(j);
        plat_mutex_lock(&lock);
        if (!(first = j->next)) end = &first;
        done++;
        open_[j->kind]--;
        staged -= j->staged;
        if (with_range(j->kind)) __atomic_fetch_sub(&ranges, 1, __ATOMIC_RELEASE);
        if (j->value) value_done = j->value;
        if (j->kind == RQ_SUBMIT) submits_done = j->number;
        if (j->kind == RQ_PRESENT) frames_done++;
        plat_cond_broadcast(&moved);
        free(j);
    }
}

uint64_t rq_put(ReplayJob *j) {
    static int started;
    plat_mutex_lock(&lock);
    if (!started && !plat_thread_spawn(replay_thread, NULL, "vk replay", 0)) rt_fatal("vk: cannot start the replay thread");
    started = 1;
    // Under the lock, so values follow the order of the queue, which is the order they will be signalled in.
    uint64_t value = j->value = j->kind == RQ_SUBMIT || j->kind == RQ_PRESENT ? vk_sync_reserve() : 0;
    j->next = NULL;
    *end = j, end = &j->next;
    put++;
    frames_put += j->kind == RQ_PRESENT;
    if (++open_[j->kind] > most[j->kind]) most[j->kind] = open_[j->kind];
    if ((staged += j->staged) > staged_most) staged_most = staged;
    if (with_range(j->kind)) __atomic_fetch_add(&ranges, 1, __ATOMIC_RELEASE);
    plat_cond_broadcast(&moved);
    plat_mutex_unlock(&lock);
    return value;
}

// ---- waits

static void note(int why, uint64_t ns, int waited) {   // with the lock
    for (int i = 0; i < 2; i++) {
        Waits *w = &(i ? over_run : lately)[why];
        w->calls++, w->waits += (uint64_t)waited, w->ns += ns;
    }
}

void rq_waited(int why, uint64_t ns) {
    plat_mutex_lock(&lock);
    note(why, ns, ns != 0);
    plat_mutex_unlock(&lock);
}

// Until *count reaches `until`. The lock is held on the way in and out.
static void wait_for(const uint64_t *count, uint64_t until, int why) {
    uint64_t t0 = kern_now_ns(), p0 = perf_begin();
    int wait = *count < until;
    while (*count < until) plat_cond_wait(&moved, &lock);
    note(why, wait ? kern_now_ns() - t0 : 0, wait);
    if (wait) perf_end(PERF_DRAIN, p0);
}

void rq_frame(void) {
    plat_mutex_lock(&lock);
    wait_for(&frames_done, frames_put, RW_FRAME);
    plat_mutex_unlock(&lock);
}

// Jobs put after the call are not waited for: other threads of the game go on while this one waits.
void rq_drain(int why) {
    plat_mutex_lock(&lock);
    uint64_t until = put;
    int wait = done < until;
    plat_mutex_unlock(&lock);
    // Up to a whole replay: the game's other threads get the virtual core. It is given and taken without the lock, for
    // the thread that has the core may want the queue.
    int away = wait ? kern_core_away() : 0;
    plat_mutex_lock(&lock);
    wait_for(&done, until, why);
    plat_mutex_unlock(&lock);
    if (away) kern_core_back(&away);
}

void rq_until_value(uint64_t value) {
    plat_mutex_lock(&lock);
    while (value_done < value) plat_cond_wait(&moved, &lock);
    plat_mutex_unlock(&lock);
}

// ---- questions

int rq_over(int kind, uint64_t lo, uint64_t hi, const void *pool, int in_virtual) {
    if (!__atomic_load_n(&ranges, __ATOMIC_ACQUIRE)) return 0;
    int hit = 0;
    plat_mutex_lock(&lock);
    for (const ReplayJob *j = first; j && !hit; j = j->next)
        hit = j->kind == kind && ((j->lo < hi && lo < j->hi) || (pool && j->pool == pool) || (in_virtual && j->physical));
    plat_mutex_unlock(&lock);
    return hit;
}

int rq_any(int kind, int (*of)(uint64_t lo, uint64_t bytes)) {
    if (!__atomic_load_n(&ranges, __ATOMIC_ACQUIRE)) return 0;
    int hit = 0;
    plat_mutex_lock(&lock);
    for (const ReplayJob *j = first; j && !hit; j = j->next) hit = j->kind == kind && of(j->lo, j->hi - j->lo);
    plat_mutex_unlock(&lock);
    return hit;
}

static uint64_t read_locked(const uint64_t *n) {
    plat_mutex_lock_shared(&lock);
    uint64_t v = *n;
    plat_mutex_unlock_shared(&lock);
    return v;
}
uint64_t rq_submits_done(void) { return read_locked(&submits_done); }
uint64_t rq_staged(void) { return read_locked(&staged); }

// ---- the log

static void line(const Waits *of, const char *when, uint64_t frame) {
#define X(name, text) text,
    static const char *const reason[RW_N] = {RQ_REASONS(X)};
#undef X
    char text[2048] = "";
    size_t n = 0;
    plat_mutex_lock(&lock);
    for (int i = 0; i < RW_N; i++)
        if (of[i].calls)   // at most about 90 characters each
            n += (size_t)snprintf(text + n, sizeof text - n, " %s %llu calls, %llu waited %.1f ms;", reason[i],
                                  (unsigned long long)of[i].calls, (unsigned long long)of[i].waits, (double)of[i].ns / 1e6);
    snprintf(text + n, sizeof text - n, " queued now/most: pool_fini %d/%d, write_texels %d/%d (%.1f/%.1f MiB staging)",
             open_[RQ_TEARDOWN], most[RQ_TEARDOWN], open_[RQ_TEXELS], most[RQ_TEXELS], (double)staged / (1 << 20),
             (double)staged_most / (1 << 20));
    memcpy(most, open_, sizeof most), staged_most = staged;
    memset(lately, 0, sizeof lately);
    plat_mutex_unlock(&lock);
    rt_log("vk: replay queue %s frame %llu:%s", when, (unsigned long long)frame, text);
}

void rq_log(uint64_t frame) { line(lately, "at", frame); }
void rq_log_run(uint64_t frame) { if (read_locked(&put)) line(over_run, "over the run to", frame); }
