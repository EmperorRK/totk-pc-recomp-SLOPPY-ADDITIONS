// The flight recorder (flight.h). Each present writes one record into a ring; a trigger lets it run a little longer, so
// the save also shows what came after, and then hands a copy to a thread that writes
//   <TOTK_FLIGHT_DIR>/<YYYYMMDD-HHMMSS>-f<frame>/frames.tsv    a line per frame
//                                               /f<frame>.png   its picture (TOTK_FLIGHT_THUMBS)
// tools/flight_view.py reads them. All memory is taken at the start: recording and a crash allocate nothing.
#include "flight.h"

#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "gfx.h"
#include "input.h"
#include "platform/platform.h"
#include "png_thumb.h"

enum { AFTER = 30, SPIKE_WARMUP = 30, AT_MAX = 16, ROW_MAX = 640 };
#define SPIKE_PAUSE_NS 10000000000ull

// ---- the columns
typedef struct {
    uint64_t frame, since_ns;       // since_ns: from the first record
    uint32_t interval_us, wait_us[PERF_N], exec[PERF_EX_N], shaders, count[PERF_CNT_N];
} Record;

static const char *const columns =
    "frame\tt_ms\tinterval_ms"
    "\tpace_ms\tfence_ms\tdrain_ms\tpipe_ms\txlate_ms\ttex_ms\tastc_ms"             // PERF_*
    "\tsubmits\tpasses\tdraws\tdraws_seen\tclears\tcopies\tdispatches"              // PERF_EX_*
    "\tshaders_xlated"
    "\tpipe_bg_used\tdraws_skip_pipe\ttex_up\ttex_reup\tdraws_skip_shader\tpipe_waited\toneshot_waited"   // PERF_CNT_*
    "\tpipe_built\ttex_new\ttex_alias\twb_done\twb_skip"
    "\tthumb\n";
_Static_assert(PERF_N == 7 && PERF_EX_N == 7 && PERF_CNT_N == 12, "a new kind needs its column");

// Text without printf, whose float conversion may allocate: a crash writes through this too.
static char *text(char *p, const char *s) {
    while (*s) *p++ = *s++;
    return p;
}

static char *number(char *p, uint64_t v) {
    char digits[20];
    int n = 0;
    do digits[n++] = (char)('0' + v % 10);
    while (v /= 10);
    while (n) *p++ = digits[--n];
    return p;
}

// v in units of 1/scale with `places` digits after the point, rounded
static char *decimal(char *p, uint64_t v, uint64_t scale, int places) {
    uint64_t ten = places == 1 ? 10 : 100, x = (v * ten + scale / 2) / scale;
    p = number(p, x / ten);
    *p++ = '.';
    if (places == 2) *p++ = (char)('0' + x / 10 % 10);
    *p++ = (char)('0' + x % 10);
    return p;
}

static char *row(char *p, const Record *r, int picture) {
    p = number(p, r->frame), *p++ = '\t';
    p = decimal(p, r->since_ns, 1000000, 1), *p++ = '\t';
    p = decimal(p, r->interval_us, 1000, 2);
    for (int i = 0; i < PERF_N; i++) *p++ = '\t', p = decimal(p, r->wait_us[i], 1000, 2);
    for (int i = 0; i < PERF_EX_N; i++) *p++ = '\t', p = number(p, r->exec[i]);
    *p++ = '\t', p = number(p, r->shaders);
    for (int i = 0; i < PERF_CNT_N; i++) *p++ = '\t', p = number(p, r->count[i]);
    *p++ = '\t', *p++ = picture ? '1' : '0', *p++ = '\n';
    return p;
}

// The first lines: what caused the save, and the columns' names
static char *head(char *p, const char *why, uint64_t frame, uint64_t interval_us) {
    p = text(number(text(text(text(p, "# totk flight dump: "), why), " at frame "), frame), ", interval ");
    return text(text(decimal(p, interval_us, 1000, 1), " ms\n"), columns);
}

// ---- state
typedef struct { const char *why; uint64_t frame, interval_us; } Trigger;

int flight_on;
static int size, pictures;                 // records in the ring; TOTK_FLIGHT_THUMBS
static Record *ring;
static uint64_t written;                   // records so far; the newest is ring[(written - 1) % size]
static uint64_t started_ns, prev_shaders;
static uint64_t cost_ns, cost_max_ns;      // render-thread time spent here

static char folder[PLAT_PATH_MAX];
static char crash_folder[PLAT_PATH_MAX + 32], crash_path[PLAT_PATH_MAX + 48];
static PlatAppend *crash_file;   // open from the start: Windows itself allocates to open a file, and a crash must not

static uint64_t spike_ns, spike_at, at_frame[AT_MAX];
static int at_n;
static Trigger pending;                    // why NULL: none
static uint64_t save_at;                   // the frame that ends the pending recording

// One save at a time: the render thread fills this while busy is 0, the writer empties it
static struct {
    int busy, n;
    Trigger trigger;
    Record *records;
    uint8_t *has_picture, *pixels;
    void *png;
    char *table;
    PlatEvent go;
} save;

// ---- the writer
static int write_pictures(const char *dir) {
    int made = 0;
    // Oldest first, before the ring comes round to them. The newest few may still be on their way: once more after a rest
    for (int round = 0; round < 2; round++) {
        if (round) plat_sleep_ms(200);
        for (int i = round && save.n > 8 ? save.n - 8 : 0; i < save.n; i++) {
            char path[PLAT_PATH_MAX + 96];
            uint64_t frame = save.records[i].frame;
            if (save.has_picture[i] || !vk_thumbs_read(frame, save.pixels)) continue;
            snprintf(path, sizeof path, "%s/f%06llu.png", dir, (unsigned long long)frame);
            save.has_picture[i] = (uint8_t)png_write(path, save.pixels, FLIGHT_THUMB_W, FLIGHT_THUMB_H, save.png);
            made += save.has_picture[i];
        }
    }
    return made;
}

static void write_save(void) {
    uint64_t begun = plat_now_ms();
    const Trigger *t = &save.trigger;
    char dir[PLAT_PATH_MAX + 64], path[PLAT_PATH_MAX + 80], stamp[32];
    struct tm now;
    plat_local_time(&now);
    strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", &now);
    snprintf(dir, sizeof dir, "%s/%s-f%llu", folder, stamp, (unsigned long long)t->frame);
    plat_file_mkdir_p(dir);
    memset(save.has_picture, 0, (size_t)save.n);
    int made = pictures ? write_pictures(dir) : 0;
    snprintf(path, sizeof path, "%s/frames.tsv", dir);
    char *p = head(save.table, t->why, t->frame, t->interval_us);
    for (int i = 0; i < save.n; i++) p = row(p, &save.records[i], save.has_picture[i]);
    if (!plat_file_write(path, save.table, (size_t)(p - save.table))) {
        rt_log("flight: cannot write %s", path);
        return;
    }
    rt_log("flight: dump %s: %s at frame %llu (%.1f ms), frames %llu-%llu, %d thumbnails, written in %llu ms; recorder %.1f us "
           "per frame (max %.0f us)",
           dir, t->why, (unsigned long long)t->frame, t->interval_us / 1e3, (unsigned long long)save.records[0].frame,
           (unsigned long long)save.records[save.n - 1].frame, made, (unsigned long long)(plat_now_ms() - begun),
           cost_ns / 1e3 / (double)written, cost_max_ns / 1e3);
}

static void writer(void *arg) {
    (void)arg;
    plat_thread_priority(PLAT_PRIO_BELOW_NORMAL);
    for (;;) {
        plat_event_wait(&save.go);
        write_save();
        __atomic_store_n(&save.busy, 0, __ATOMIC_RELEASE);
    }
}

// ---- the render thread
static void trigger(const PerfFrame *f, const char *why) {
    if (pending.why) return;   // the save under way shows this frame too
    pending = (Trigger){why, f->number, f->interval / 1000};
    save_at = f->number + (uint64_t)(AFTER < size / 4 ? AFTER : size / 4);
}

static void hand_over(void) {
    if (__atomic_load_n(&save.busy, __ATOMIC_ACQUIRE)) return;   // the one before is still being written: next frame
    save.n = written < (uint64_t)size ? (int)written : size;
    int first = (int)((written - (uint64_t)save.n) % (uint64_t)size), to_end = size - first;
    if (to_end > save.n) to_end = save.n;
    memcpy(save.records, ring + first, (size_t)to_end * sizeof *ring);
    memcpy(save.records + to_end, ring, (size_t)(save.n - to_end) * sizeof *ring);
    save.trigger = pending;
    pending.why = NULL;
    __atomic_store_n(&save.busy, 1, __ATOMIC_RELEASE);
    plat_event_set(&save.go);
}

void flight_frame(const PerfFrame *f) {
    uint64_t begun = kern_now_ns(), keys, shaders;
    if (!written) started_ns = f->now;
    gfx_shader_counts(&keys, &shaders);
    Record *r = &ring[written % (uint64_t)size];
    *r = (Record){.frame = f->number, .since_ns = f->now - started_ns, .interval_us = (uint32_t)(f->interval / 1000),
                  .shaders = (uint32_t)(shaders - prev_shaders)};
    prev_shaders = shaders;
    for (int i = 0; i < PERF_N; i++) r->wait_us[i] = (uint32_t)(f->of.wait[i] / 1000);
    for (int i = 0; i < PERF_EX_N; i++) r->exec[i] = (uint32_t)f->of.exec[i];
    for (int i = 0; i < PERF_CNT_N; i++) r->count[i] = (uint32_t)f->of.count[i];
    __atomic_store_n(&written, written + 1, __ATOMIC_RELEASE);

    static int held;
    int key = input_flight_key();
    if (key && !held) trigger(f, "F8");
    held = key;
    for (int i = 0; i < at_n; i++)
        if (at_frame[i] == f->number) trigger(f, "TOTK_FLIGHT_AT");
    if (spike_ns && f->interval > spike_ns && written > SPIKE_WARMUP && (!spike_at || f->now - spike_at >= SPIKE_PAUSE_NS)) {
        if (!pending.why) spike_at = f->now;
        trigger(f, "spike");
    }
    if (pending.why && f->number >= save_at) hand_over();

    uint64_t cost = kern_now_ns() - begun;
    cost_ns += cost;
    if (cost > cost_max_ns) cost_max_ns = cost;
}

// ---- a crash, on whichever thread it hit
const char *flight_crash(void) {
    static int once;
    static char piece[16384];   // not on the stack: a stack overflow may be what crashed
    uint64_t end = __atomic_load_n(&written, __ATOMIC_ACQUIRE);
    if (!flight_on || !end || !crash_file || __atomic_exchange_n(&once, 1, __ATOMIC_RELAXED)) return NULL;
    // The render thread may still run: it writes over the oldest record of a full ring, so that one is left out
    uint64_t first = end < (uint64_t)size ? 0 : end - (uint64_t)size + 1;
    const Record *last = &ring[(end - 1) % (uint64_t)size];
    int ok = 1;
    char *p = head(piece, "crash", last->frame, last->interval_us);
    for (; first < end; first++) {
        p = row(p, &ring[first % (uint64_t)size], 0);
        if (p + ROW_MAX <= piece + sizeof piece && first + 1 < end) continue;
        ok &= plat_append_write(crash_file, piece, (size_t)(p - piece));
        p = piece;
    }
    crash_file = NULL;   // never closed: the process is about to end, and what was written stays
    return ok ? crash_folder : NULL;
}

void flight_end(void) {
    PlatAppend *file = __atomic_exchange_n(&crash_file, NULL, __ATOMIC_RELAXED);
    if (file && plat_fs_unlink(crash_path) == PLAT_FS_OK) plat_fs_rmdir(crash_folder);
}

// ---- start
static int whole(const char *name, int otherwise) {
    const char *v = cfg_get(name);
    return v && *v ? atoi(v) : otherwise;
}

static void read_frames(const char *list) {
    char *end;
    for (; list && at_n < AT_MAX; list = *end == ',' ? end + 1 : end) {
        unsigned long long v = strtoull(list, &end, 10);
        if (end == list) return;
        at_frame[at_n++] = v;
    }
}

// TOTK_FLIGHT_DIR, else the folder "flight" beside totk.exe's folder
static void find_folder(void) {
    char path[PLAT_PATH_MAX + 16], *sep;
    const char *set = cfg_get("TOTK_FLIGHT_DIR");
    if (set && *set) snprintf(path, sizeof path, "%s", set);
    else if (plat_exe_path(path, PLAT_PATH_MAX) && (sep = plat_last_sep(path))) strcpy(sep, "/../flight");
    else strcpy(path, "flight");
    if (!plat_full_path(path, folder, sizeof folder)) snprintf(folder, sizeof folder, "%s", path);
    char stamp[32];
    struct tm now;
    plat_local_time(&now);
    strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", &now);
    snprintf(crash_folder, sizeof crash_folder, "%s/%s-crash", folder, stamp);   // the start's time: a crash asks no clock
    snprintf(crash_path, sizeof crash_path, "%s/frames.tsv", crash_folder);
}

void flight_init(void) {
    if (strcmp(cfg_value("TOTK_FLIGHT"), "1")) return;
    size = whole("TOTK_FLIGHT_FRAMES", 600);
    size = size < 64 ? 64 : size > 7200 ? 7200 : size;
    pictures = whole("TOTK_FLIGHT_THUMBS", 1) != 0;
    spike_ns = (uint64_t)cfg_int("TOTK_FLIGHT_SPIKE_MS") * 1000000u;
    read_frames(cfg_get("TOTK_FLIGHT_AT"));
    find_folder();
    ring = calloc((size_t)size, sizeof *ring);
    save.records = malloc((size_t)size * sizeof *ring);
    save.has_picture = malloc((size_t)size);
    save.table = malloc(((size_t)size + 2) * ROW_MAX);
    if (pictures) {
        save.pixels = malloc(4 * FLIGHT_THUMB_W * FLIGHT_THUMB_H);
        save.png = malloc(png_scratch(FLIGHT_THUMB_W, FLIGHT_THUMB_H));
    }
    plat_event_init(&save.go, 0, 0);
    if (!ring || !save.records || !save.has_picture || !save.table || (pictures && (!save.pixels || !save.png)) ||
        !plat_thread_spawn(writer, NULL, "flight dump", 0)) {
        rt_log("flight: no memory for %d records, off", size);
        return;
    }
    plat_file_mkdir_p(crash_folder);
    crash_file = plat_append_open(crash_path);
    if (pictures) vk_thumbs_enable(size);
    flight_on = 1;
    rt_log("flight: on: last %d frames, %s; dump on F8, on a frame over %llu ms (one per 10 s)%s, to %s", size,
           pictures ? "thumbnails 320x180" : "no thumbnails", (unsigned long long)(spike_ns / 1000000),
           spike_ns ? "" : " (spike trigger off)", folder);
    if (pictures)
        rt_log("flight: memory: records %zu KB, thumbnail ring %zu MB (host-visible)", 2 * (size_t)size * sizeof *ring >> 10,
               (size_t)size * 4 * FLIGHT_THUMB_W * FLIGHT_THUMB_H >> 20);
}
