// Where the threads' time goes, for developers. TOTK_TRACE=sched logs every 120 presents what the busiest threads did and what
// the presenting and the main thread waited for. TOTK_CRIT, together with it, records every change of every thread over some
// frames for tools/crit_path.py. And the numbers perf.c shows about processor time.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "kern_int.h"
#include "prof.h"

static const char *const names[DOINGS] = {"off", "run", "core", "host", "sleep", "sync", "cv", "lock", "addr"};
static RtThread *presenter;   // only compared

// What one thread waited for: by what it was, and by who ended it
typedef struct { uint64_t ns, object; uint32_t woken_by; int doing; } Reason;
enum { REASONS_KEPT = 32, REASONS_SHOWN = 4 };
typedef struct { Reason list[REASONS_KEPT]; } Reasons;

static struct {   // since the last report
    Reasons of_presenter, of_main;
    uint64_t asked;                              // threads asked to give way
    Delays gave_way;                             // how long that took
    uint64_t sync_calls, sync_waits;
    struct { uint64_t count, ns; } core_waits[REASONS];
} totals;

static void add_delay(Delays *d, uint64_t ns) {
    d->count++;
    d->ns += ns;
    if (ns > d->longest) d->longest = ns;
}

static void add_reason(Reasons *r, Reason new) {
    for (int i = 0; i < REASONS_KEPT; i++) {
        Reason *e = &r->list[i];
        if (e->ns && (e->object != new.object || e->woken_by != new.woken_by || e->doing != new.doing)) continue;
        new.ns += e->ns;
        *e = new;
        return;
    }
}

// ---------------------------------------------------------------- the recording for tools/crit_path.py, which knows this format

enum { CHANGED, WOKEN, PRESENTED };
typedef struct { uint64_t time, object; uint32_t thread, by; uint16_t what, doing; uint32_t unused; } Change;   // by: who woke it
enum { MOST_CHANGES = 1 << 22 };   // 128 MiB: about 2000 frames of a fight
static struct { Change *list; uint32_t count; int on; } record;

static void add_change(int what, const RtThread *t, uint32_t by, int doing, uint64_t object, uint64_t time) {
    if (record.on && record.count < MOST_CHANGES)
        record.list[record.count++] = (Change){time, object, t ? t->handle : 0, by, (uint16_t)what, (uint16_t)doing, 0};
}

static void write_record(void) {
    const char *path = cfg_get("TOTK_CRIT_OUT");
    if (!path || !*path) path = "crit.bin";
    FILE *f = fopen(path, "wb");
    if (!f) {
        rt_log("crit: cannot write %s", path);
        return;
    }
    uint32_t threads = 0;
    for (RtThread *t = kern_threads; t; t = t->next) threads++;
    fwrite("CRIT", 4, 1, f);
    fwrite((uint32_t[]){threads, record.count}, 4, 2, f);
    for (RtThread *t = kern_threads; t; t = t->next)
        fwrite((uint32_t[]){t->handle, (uint32_t)t->priority, (uint32_t)(t->is_main | (t == presenter) << 1), t->host_id}, 4, 4, f);
    fwrite(record.list, sizeof *record.list, record.count, f);
    fclose(f);
    rt_log("crit: %u events of %u threads in %s%s", record.count, threads, path, record.count == MOST_CHANGES ? ", which is all that fits: the last frames miss some" : "");
}

// TOTK_CRIT=<first>-<last> in frames, or w<from>-<to> in seconds of the world clock
static void record_frame(const RtThread *self, uint64_t frame) {
    static double from, to;
    static enum { UNREAD, FRAMES, SECONDS, NOTHING_LEFT } what;
    if (what == UNREAD) {
        const char *text = cfg_get("TOTK_CRIT");
        int seconds = text && *text == 'w';
        what = !text || sscanf(text + seconds, "%lf-%lf", &from, &to) != 2 || !(from < to) ? NOTHING_LEFT : seconds ? SECONDS : FRAMES;
        if (what != NOTHING_LEFT && !(record.list = malloc(MOST_CHANGES * sizeof *record.list))) what = NOTHING_LEFT;
        if (what != NOTHING_LEFT) rt_log("crit: recording %s %g-%g", seconds ? "world seconds" : "frames", from, to);
    }
    if (what == NOTHING_LEFT) return;
    double now = what == SECONDS ? (double)frame_step_world_us() / 1e6 : (double)frame;
    if (now < from) return;
    int last = what == SECONDS ? now > to : now >= to;
    record.on = 1;
    add_change(PRESENTED, self, 0, 0, frame, kern_now_ns());
    if (!last) return;
    record.on = 0;
    what = NOTHING_LEFT;
    write_record();
}

// ---------------------------------------------------------------- what the other parts report

void trace_doing(RtThread *t, int doing, uint64_t object) {
    Account *a = &t->account;
    uint64_t now = kern_now_ns();
    if (a->since) {
        uint64_t ns = now - a->since;
        a->ns[a->doing] += ns;
        if (a->doing >= IS_IN_HOST && (t == presenter || t->is_main))
            add_reason(t == presenter ? &totals.of_presenter : &totals.of_main,
                       (Reason){ns, a->object, a->doing > IS_ASLEEP ? a->woken_by : 0, a->doing});
    }
    a->doing = doing;
    a->object = object;
    a->since = now;
    add_change(CHANGED, t, a->woken_by, doing, object, now);
}

void trace_woken(RtThread *t) {
    t->account.woken_by = kern_self && kern_self != t ? kern_self->handle : 0;
    t->account.ended = kern_now_ns();
    add_change(WOKEN, t, t->account.woken_by, 0, 0, t->account.ended);
}

void trace_runs(uint64_t *since, Delays *d) {
    add_delay(d, kern_now_ns() - *since);
    *since = 0;
}

void trace_asked(RtThread *holder) {
    holder->account.asked = kern_now_ns();
    totals.asked++;
}

void trace_gave_way(RtThread *t) {
    if (!t->account.asked) return;
    trace_runs(&t->account.asked, &totals.gave_way);
    t->account.gave_way++;
}

void trace_core_wait(int reason, uint64_t ns) {
    totals.core_waits[reason].count++;
    totals.core_waits[reason].ns += ns;
}

void trace_count_sync(int waits) {
    totals.sync_calls++;
    totals.sync_waits += (uint64_t)waits;
}

// ---------------------------------------------------------------- the report

enum { BUSIEST = 8 };
typedef struct {
    uint32_t handle;
    int priority;
    uint64_t cores, entry, processor_ns;
    Account account;
} Row;

static uint64_t busy(const Account *a) { return a->ns[IS_RUNNING] + a->ns[IS_WITHOUT_CORE] + a->ns[IS_IN_HOST]; }
static double average_us(const Delays *d) { return d->count ? (double)d->ns / 1e3 / (double)d->count : 0; }
static double percent(uint64_t part, uint64_t whole) { return 100.0 * (double)part / (double)whole; }

// tools/perf_summary.py reads the first line of a thread
static void log_row(const Row *r, uint64_t span, int presents) {
    char shares[256], where[128];
    const Account *a = &r->account;
    int n = 0;
    for (int i = IS_RUNNING; i < DOINGS; i++) n += snprintf(shares + n, sizeof shares - (size_t)n, " %s %.0f%%", names[i], percent(a->ns[i], span));
    rt_log("sched: %s%#x p%d m%llx%s cpu %.0f%% blocks %llu preempted %llu (%s)", presents ? "render " : "", r->handle, r->priority,
           (unsigned long long)r->cores, shares, percent(r->processor_ns, span), (unsigned long long)a->waits, (unsigned long long)a->gave_way,
           r->entry ? ldr_describe(r->entry, where, sizeof where) : "main");
    rt_log("sched:   %#x wake to run avg %.1f us max %.0f us (%llu), core grant to run avg %.1f us max %.0f us (%llu), sleep %llu asked avg "
           "%.1f us took avg %.1f us", r->handle, average_us(&a->to_run), (double)a->to_run.longest / 1e3, (unsigned long long)a->to_run.count,
           average_us(&a->on_core), (double)a->on_core.longest / 1e3, (unsigned long long)a->on_core.count, (unsigned long long)a->sleeps,
           a->sleeps ? (double)a->sleep_wanted / 1e3 / (double)a->sleeps : 0, a->sleeps ? (double)a->sleep_taken / 1e3 / (double)a->sleeps : 0);
    if (a->spins)
        rt_log("sched:   %#x spin wait passes %llu, core handoffs %llu, last at %s", r->handle, (unsigned long long)a->spins,
               (unsigned long long)a->spin_hands, ldr_describe(a->spin_at, where, sizeof where));
}

static void log_reasons(Reasons *r, const char *whose, uint64_t span) {
    for (int n = 1; n <= REASONS_SHOWN; n++) {
        Reason *most = r->list;
        for (Reason *e = r->list; e < r->list + REASONS_KEPT; e++)
            if (e->ns > most->ns) most = e;
        if (!most->ns) return;
        char by[32] = "";
        if (most->woken_by) snprintf(by, sizeof by, ", woken by %#x", most->woken_by);
        rt_log("sched: %s wait %d: %s on %s%#llx%s: %.1f%%", whose, n, names[most->doing], most->doing == IS_IN_HOST ? "exe+" : "",
               (unsigned long long)most->object, by, percent(most->ns, span));
        most->ns = 0;
    }
}

static void report(uint64_t frame) {
    static uint64_t last;
    static __typeof__(totals) was;
    static Row rows[BUSIEST + 1];
    RtThread *self = kern_self;
    int count = 0;
    uint64_t run = 0, without_core = 0;
    kern_lock();
    if (presenter != self) memset(&totals.of_presenter, 0, sizeof totals.of_presenter);
    presenter = self;
    record_frame(self, frame);
    if (frame % 120) {
        kern_unlock();
        return;
    }
    uint64_t now = kern_now_ns(), span = now - last;
    int first = !last;
    last = now;
    for (RtThread *t = kern_threads; t; t = t->next) {
        trace_doing(t, t->account.doing, t->account.object);   // up to now
        run += t->account.ns[IS_RUNNING];
        without_core += t->account.ns[IS_WITHOUT_CORE];
    }
    RtThread *top[BUSIEST + 1] = {self};   // this thread, and the busiest others
    int others = self != NULL;
    count = others;
    for (RtThread *t = kern_threads; t; t = t->next) {
        if (t == self) continue;
        int i = count;
        for (; i > others && busy(&t->account) > busy(&top[i - 1]->account); i--)
            if (i <= BUSIEST) top[i] = top[i - 1];
        if (i <= BUSIEST) top[i] = t;
        if (count <= BUSIEST) count++;
    }
    for (int i = 0; i < count; i++) {
        RtThread *t = top[i];
        uint64_t all = t->host_id ? plat_thread_cpu_ns(t->host_id) : 0, before = t->account.processor_ns;
        rows[i] = (Row){t->handle, t->priority, t->cores, t->entry, before && all > before ? all - before : 0, t->account};
        t->account.processor_ns = all;
    }
    for (RtThread *t = kern_threads; t; t = t->next) {
        Account *a = &t->account;
        *a = (Account){.doing = a->doing, .since = a->since, .object = a->object, .woken_by = a->woken_by, .ended = a->ended, .granted = a->granted,
                       .asked = a->asked, .processor_ns = a->processor_ns};
    }
    was = totals;
    memset(&totals, 0, sizeof totals);
    kern_unlock();
    if (first) return;
    rt_log("sched: frame %llu: %.2f s, cores busy %.2f of %d, core wait %.2f thread-s, preempt req %llu released %llu avg %.2f ms max %.2f ms, "
           "WaitSynchronization %llu calls %llu blocks%s", (unsigned long long)frame, (double)span / 1e9, (double)run / (double)span, CORES,
           (double)without_core / 1e9, (unsigned long long)was.asked, (unsigned long long)was.gave_way.count, average_us(&was.gave_way) / 1e3,
           (double)was.gave_way.longest / 1e6, (unsigned long long)was.sync_calls, (unsigned long long)was.sync_waits,
           self ? "" : " (render thread is not a guest thread)");
    rt_log("sched: waits for a core: %.2f ms (%llu) on game code, %.2f ms (%llu) on host calls, %.2f ms (%llu) on threads as good or better",
           (double)was.core_waits[REASON_GAME].ns / 1e6, (unsigned long long)was.core_waits[REASON_GAME].count,
           (double)was.core_waits[REASON_HOST].ns / 1e6, (unsigned long long)was.core_waits[REASON_HOST].count,
           (double)was.core_waits[REASON_NOT_BETTER].ns / 1e6, (unsigned long long)was.core_waits[REASON_NOT_BETTER].count);
    for (int i = 0; i < count; i++) log_row(&rows[i], span, i < others);
    log_reasons(&was.of_presenter, "render", span);
    log_reasons(&was.of_main, "main", span);
}

void kern_present(uint64_t frame) {
    if (TRACING) report(frame);
    if (frame && frame % 600 == 0) interrupt_log(frame);
}

// ---------------------------------------------------------------- processor time

enum { MOST_THREADS = 128 };
typedef struct { uint32_t id; int is_main; uint64_t cycles; } Clock;

static int host_threads(Clock *list, int most) {
    int n = 0;
    kern_lock();
    for (RtThread *t = kern_threads; t && n < most; t = t->next)
        if (t->host_id) list[n++] = (Clock){t->host_id, t->is_main, 0};
    kern_unlock();
    return n;
}

int kern_guest_tids(uint32_t *ids, int most) {
    Clock list[MOST_THREADS];
    int n = host_threads(list, most < MOST_THREADS ? most : MOST_THREADS);
    for (int i = 0; i < n; i++) ids[i] = list[i].id;
    return n;
}

// The system counts a thread's processor cycles, and says nowhere how many there are in a second. 0 if it does not count
static double cycles_per_ns(void) {
    static double rate = -1;
    if (rate >= 0) return rate;
    enum { TIME_NS = 50000000 };
    uint32_t self = plat_thread_id();
    uint64_t cycles = plat_thread_cycles(self), begin = plat_now_ns(), now;
    do now = plat_now_ns();
    while (now - begin < TIME_NS);
    rate = (double)(plat_thread_cycles(self) - cycles) / (double)(now - begin);
    rt_log("perf: thread cycle clock calibrated: %.3f cycles per ns", rate);
    return rate;
}

// Since the last call: of the main thread, and of all others but those that draw. On one thread only
void kern_chain_cpu(uint64_t *main_ns, uint64_t *workers_ns) {
    static Clock last[MOST_THREADS];
    static int last_count;
    Clock now[MOST_THREADS];
    uint64_t of_main = 0, of_workers = 0;
    double rate = cycles_per_ns();
    *main_ns = *workers_ns = 0;
    if (!(rate > 0)) return;
    int n = host_threads(now, MOST_THREADS);
    for (int i = 0; i < n; i++) {
        now[i].cycles = plat_thread_cycles(now[i].id);
        for (int k = 0; k < last_count; k++) {
            if (last[k].id != now[i].id) continue;
            uint64_t used = now[i].cycles > last[k].cycles ? now[i].cycles - last[k].cycles : 0;
            if (now[i].is_main) of_main += used;
            else if (now[i].id != prof_render_tid && now[i].id != prof_replay_tid) of_workers += used;
            last[k].id = 0;
        }
    }
    for (int k = 0; k < last_count; k++)
        if (last[k].id) plat_thread_cycles_forget(last[k].id);   // it has ended
    memcpy(last, now, sizeof last);
    last_count = n;
    *main_ns = (uint64_t)((double)of_main / rate);
    *workers_ns = (uint64_t)((double)of_workers / rate);
}
