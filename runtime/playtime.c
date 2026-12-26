// How long the player has played, over all runs, for the Game tab of the settings menu (ui/menu.cpp tab_game). The game
// counts it nowhere a player can see.
//
// A thread wakes every second. The second counts when the window has the focus and the game has shown a frame since the
// last wake: so loading screens and menus count, but not the shader preparation before the first frame, a game that
// hangs, or one left in the background. A PC that slept wakes up to a very long second, which counts as two.
//
// The total is kept beside the saves, so it moves with them: <profile>/playtime.txt holds "total_seconds <n>". It is
// written every half minute while it grows, and when the game ends (boot.c, svc.c and window_state.c call playtime_save),
// so a crash costs half a minute at most. Nothing may ever lose a player's number: a file that reads otherwise is copied to
// playtime.txt.bad before a new count begins, and when that fails, or the file cannot be read, nothing is counted this
// run. A scripted run (--seconds) shows the total and does not count.
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gfx.h"
#include "host.h"
#include "platform/platform.h"

enum { WAKE_MS = 1000, LONGEST_MS = 2 * WAKE_MS, WRITE_EVERY_MS = 30000 };
#define TOTAL_CAP_S (100ull * 365 * 24 * 3600)   // a hundred years; a file that says more is damaged

static PlatMutex lock = PLAT_MUTEX_INIT;   // for everything below
static struct {
    enum { UNREAD, COUNTING, OFF } state;
    uint64_t before_ms, now_ms;            // played in earlier runs, and in this one
    uint64_t written_s;                    // what the file says
    char file[1100];
} play;

// ---- the file
// Reads the n bytes of a playtime.txt: one line "total_seconds <n>" and nothing else. An editor may have put a byte order
// mark before it, and any line end after it, or none.
static int parse(const uint8_t *b, uint64_t n, uint64_t *seconds) {
    static const char mark[] = "\xEF\xBB\xBF", key[] = "total_seconds";
    const uint8_t *end = b + n;
    if (n >= 3 && !memcmp(b, mark, 3)) b += 3;
    if ((size_t)(end - b) < sizeof key || memcmp(b, key, sizeof key - 1)) return 0;
    const uint8_t *gap = b += sizeof key - 1;
    while (b < end && (*b == ' ' || *b == '\t')) b++;
    const uint8_t *number = b;
    uint64_t v = 0;
    for (; b < end && *b >= '0' && *b <= '9'; b++)
        if ((v = v * 10 + (*b - '0')) > TOTAL_CAP_S) return 0;
    if (number == gap || b == number) return 0;
    if (b < end && *b == '\r') b++;
    if (b < end && *b == '\n') b++;
    if (b < end) return 0;
    *seconds = v;
    return 1;
}

// Holding lock. The file's bytes, malloc'd; NULL when it cannot be read, with *missing 1 when there is none.
static uint8_t *read_file(uint64_t *n, int *missing) {
    int err = 0;
    PlatFileId id = {0};
    uint8_t *b = NULL;
    PlatFile *f = plat_fs_open(play.file, 0, &err);
    *missing = !f && err == PLAT_FS_NOT_FOUND;
    if (!f) return NULL;
    if (plat_file_id(f, &id) && id.size <= INT32_MAX && (b = malloc((size_t)id.size + 1)) && id.size &&
        plat_file_pread(f, b, (uint32_t)id.size, 0) != (int64_t)id.size) {
        free(b);
        b = NULL;
    }
    plat_file_close(f);
    *n = id.size;
    return b;
}

// Holding lock. The total so far, from the profile's folder.
static void load(const char *profile) {
    uint64_t n = 0, seconds = 0;
    int missing;
    if (play.state != UNREAD) return;
    play.state = OFF;
    if (!profile || !*profile || snprintf(play.file, sizeof play.file, "%s/playtime.txt", profile) >= (int)sizeof play.file) {
        rt_log("playtime: no profile directory; play time is not counted");
        return;
    }
    uint8_t *text = read_file(&n, &missing);
    if (missing) {
        play.state = COUNTING;
        rt_log("playtime: no %s yet; counting from zero", play.file);
    } else if (!text) {
        rt_log("playtime: cannot read %s; play time is not counted", play.file);
    } else if (parse(text, n, &seconds)) {
        play.state = COUNTING;
        play.before_ms = seconds * 1000;
        play.written_s = seconds;
        rt_log("playtime: %" PRIu64 " h %02" PRIu64 " min played before this run (%s)", seconds / 3600, seconds / 60 % 60,
               play.file);
    } else {
        char copy[sizeof play.file + 8];
        snprintf(copy, sizeof copy, "%s.bad", play.file);
        if (plat_file_write_atomic(copy, text, (size_t)n)) play.state = COUNTING;
        rt_log("playtime: %s does not read as \"total_seconds <n>\"; %s", play.file, play.state == COUNTING
                   ? "kept as playtime.txt.bad, counting from zero"
                   : "could not keep a copy; play time is not counted");
    }
    free(text);
}

// Holding lock.
static void write_total(void) {
    char text[48];
    uint64_t seconds = (play.before_ms + play.now_ms) / 1000;
    if (play.state != COUNTING || seconds == play.written_s) return;
    int n = snprintf(text, sizeof text, "total_seconds %" PRIu64 "\n", seconds);
    if (plat_file_write_atomic(play.file, text, (size_t)n)) play.written_s = seconds;
    else rt_log("playtime: cannot write %s", play.file);
}

void playtime_save(void) {
    plat_mutex_lock(&lock);
    write_total();
    plat_mutex_unlock(&lock);
}

int playtime_get(uint64_t *total_s, uint64_t *session_s) {
    plat_mutex_lock(&lock);
    int known = play.state == COUNTING;
    *total_s = (play.before_ms + play.now_ms) / 1000;
    *session_s = play.now_ms / 1000;
    plat_mutex_unlock(&lock);
    return known;
}

// ---- the count
// Holding lock. A wake at now, ms after the last one.
static void tick_locked(uint64_t now, uint64_t ms, int playing, uint64_t *last_write) {
    if (playing) play.now_ms += ms < LONGEST_MS ? ms : LONGEST_MS;
    if (now - *last_write < WRITE_EVERY_MS) return;
    *last_write = now;
    write_total();
}

static void count(void *arg) {
    (void)arg;
    uint64_t woke = plat_now_ms(), wrote = woke, shown = gfx_stats().frames;
    plat_thread_priority(PLAT_PRIO_BELOW_NORMAL);
    for (;;) {
        plat_sleep_ms(WAKE_MS);
        uint64_t now = plat_now_ms(), frames = gfx_stats().frames;
        int playing = frames != shown && gfx_window_focused();
        plat_mutex_lock(&lock);
        tick_locked(now, now - woke, playing, &wrote);
        plat_mutex_unlock(&lock);
        woke = now, shown = frames;
    }
}

void playtime_init(void) {
    const RtConfig *cfg = rt_config();
    plat_mutex_lock(&lock);
    int first = play.state == UNREAD;
    load(cfg->profile);   // now, so the Game tab has the total from the first frame on
    int counts = first && play.state == COUNTING;
    plat_mutex_unlock(&lock);
    if (!counts) return;
    if (cfg->seconds > 0) rt_log("playtime: a scripted run (--seconds); play time is shown, not counted");
    else if (!plat_thread_spawn(count, NULL, "playtime", 0))
        rt_log("playtime: cannot start its thread; play time is not counted");
}

// ---- --probe-playtime: the file as it may be found, and a count that is written and read again, in a folder beside
// totk.exe. Needs no game files.
static void reset(void) { memset(&play, 0, sizeof play); }

static int file_is(const char *path, const char *want) {
    uint64_t n = 0;
    if (!*want) return plat_file_size(path) == 0;
    char *text = (char *)plat_file_read(path, &n);
    int same = text && n == strlen(want) && !memcmp(text, want, (size_t)n);
    free(text);
    return same;
}

int probe_playtime(void) {
    static const struct { const char *text; int64_t seconds; } texts[] = {   // -1: damaged
        {"total_seconds 42\n", 42}, {"total_seconds 42\r\n", 42}, {"total_seconds 42", 42}, {"total_seconds\t 42", 42},
        {"\xEF\xBB\xBFtotal_seconds 7\n", 7}, {"total_seconds 3153600000\n", 3153600000}, {"total_seconds 3153600001\n", -1},
        {"total_seconds 42x", -1}, {"total_seconds -1\n", -1}, {"total_seconds42\n", -1}, {"total_seconds \n", -1},
        {"total_seconds twelve\n", -1}, {"total_seconds 42\nextra", -1}, {"total_seconds 99999999999999999999\n", -1},
        {"seconds 42\n", -1}, {"", -1},
    };
    int bad = 0;
#define MUST(c, ...) do { if (!(c)) bad++, fprintf(stderr, "FAIL playtime: " __VA_ARGS__), fputc('\n', stderr); } while (0)
    char folder[1024], file[1100], copy[1110];
    uint64_t total, session, wrote = 0;
    if (!plat_exe_path(folder, sizeof folder - 16) || !plat_last_sep(folder)) return 1;
    strcpy(plat_last_sep(folder) + 1, "playtime-probe");
    plat_file_mkdir_p(folder);
    snprintf(file, sizeof file, "%s/playtime.txt", folder);
    snprintf(copy, sizeof copy, "%s.bad", file);

    for (size_t i = 0; i < sizeof texts / sizeof *texts; i++) {
        int64_t want = texts[i].seconds;
        plat_file_delete(copy);
        MUST(plat_file_write_atomic(file, texts[i].text, strlen(texts[i].text)), "cannot write %s", file);
        reset();
        load(folder);
        MUST(playtime_get(&total, &session) && total == (uint64_t)(want < 0 ? 0 : want) && !session,
             "text %zu gives %" PRIu64 " s", i, total);
        MUST(want < 0 ? file_is(copy, texts[i].text) : !plat_file_exists(copy), "text %zu: the copy of a damaged file", i);
    }
    plat_file_delete(copy);
    plat_file_delete(file);
    reset();
    load(folder);
    MUST(playtime_get(&total, &session) && !total, "no file counts from zero");
    tick_locked(1000, 1000, 1, &wrote);
    tick_locked(2000, 1000, 0, &wrote);
    MUST(!plat_file_exists(file), "nothing is written in the first half minute");
    tick_locked(3602000, 3600000, 1, &wrote);
    playtime_get(&total, &session);
    MUST(total == 3 && session == 3, "a second played, one not, a night asleep: %" PRIu64 " s", total);
    MUST(file_is(file, "total_seconds 3\n"), "the total is written");
    reset();
    load(folder);
    MUST(playtime_get(&total, &session) && total == 3 && !session, "the next run reads it");
#undef MUST
    plat_file_delete(file);
    reset();
    fprintf(stderr, "playtime: %s (%d failures)\n", bad ? "FAILED" : "ok", bad);
    return bad != 0;
}
