// runtime/update.c's What's new, and the failures only the game sees in logs/update-fail.log: update_notes reads build-cache/update/notes.txt and hides notes older than the
// build, and the first start after an in-game update (status.json still naming the release it staged) runs one check,
// auto_update or not, then toasts a few seconds later. update.c is compiled as it is; the platform, the settings and
// the menu are replaced by the fixtures below. tests/update_notes_test.py builds and runs it.
#include <direct.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "platform/platform.h"
#include "ui_text.h"
#include "update.h"

const char rt_port_version[] = "1.3.8-custom+abc";

static char g_dir[1024];
static uint64_t g_now_ns = 1000000000ull;
static int g_auto, g_toast = -1, g_spawns, g_spawn_fails;
static char g_spawned[64], g_spawn_root[64];
static int g_failed;

#define CHECK(cond, ...)                                                                                              \
    do {                                                                                                              \
        if (!(cond)) {                                                                                                \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                                               \
            printf(__VA_ARGS__);                                                                                      \
            printf("\n");                                                                                             \
            g_failed = 1;                                                                                             \
        }                                                                                                             \
    } while (0)

// ---- fixtures

int plat_exe_path(char *out, size_t cap) { return snprintf(out, cap, "%stotk.exe", g_dir) < (int)cap; }
uint64_t plat_now_ns(void) { return g_now_ns; }
uint64_t plat_unix_time_ns(void) { return 1800000000ull * 1000000000ull; }
void plat_mutex_lock(PlatMutex *m) { (void)m; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; }
uint32_t plat_process_id(void) { return 42; }
_Noreturn void plat_exit(int code) { exit(code); }
int plat_fs_unlink(const char *path) { return remove(path) == 0; }

int plat_file_exists(const char *path) {
    FILE *f = fopen(path, "rb");
    if (f) fclose(f);
    return f != NULL;
}

uint8_t *plat_file_read(const char *path, uint64_t *size) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *buf = (uint8_t *)malloc((size_t)n + 1);
    *size = fread(buf, 1, (size_t)n, f);
    fclose(f);
    return buf;
}

int plat_file_write(const char *path, const void *data, size_t n) {
    FILE *f = fopen(path, "wb");
    if (!f) return 0;
    fwrite(data, 1, n, f);
    fclose(f);
    return 1;
}

int plat_spawn(const char *const *argv, const char *dir) {
    (void)dir;
    snprintf(g_spawned, sizeof g_spawned, "%s", argv[4]);   // python -c BOOT root <command> ...
    snprintf(g_spawn_root, sizeof g_spawn_root, "%s", argv[3]);
    g_spawns++;
    return !g_spawn_fails;
}

void plat_file_mkdir_p(const char *path) { _mkdir(path); }   // one level is all the test needs (logs/)
void plat_local_time(struct tm *out) {
    memset(out, 0, sizeof *out);
    out->tm_year = 126, out->tm_mon = 11, out->tm_mday = 18, out->tm_hour = 12;
}

void rt_log(const char *fmt, ...) { (void)fmt; }
const RtConfig *rt_config(void) {
    static RtConfig rc;
    return &rc;
}
int cfg_bool(const char *key) { return !strcmp(key, "TOTK_AUTO_UPDATE") && g_auto; }
void prof_write(void) {}
void menu_toast(int text, int ms) {
    (void)ms;
    g_toast = text;
}

// ---- helpers

static void put(const char *rel, const char *text) {
    char path[1200];
    snprintf(path, sizeof path, "%s%s", g_dir, rel);
    CHECK(plat_file_write(path, text, strlen(text)), "cannot write %s", path);
}

static char *fail_log(void) {
    char path[1200];
    snprintf(path, sizeof path, "%slogs/update-fail.log", g_dir);
    uint64_t n = 0;
    char *text = (char *)plat_file_read(path, &n);
    if (text) text[n] = 0;   // plat_file_read leaves room for it
    return text;
}

static int count(const char *text, const char *what) {
    int n = 0;
    for (const char *p = text; p && (p = strstr(p, what)); p++) n++;
    return n;
}

static void tick_for(uint64_t ms) {
    for (uint64_t t = 0; t < ms; t += 500) {
        g_now_ns += 500ull * 1000000ull;
        update_tick();
    }
}

int main(int argc, char **argv) {
    if (argc < 2) return 2;
    snprintf(g_dir, sizeof g_dir, "%s/", argv[1]);   // holds build-cache/update and build-kit (the .py made them)
    put("build-cache/rebuild.txt", "build-kit/python/python.exe\n-c\nboot\nbuild-kit\n");

    // the notes of the release this build is: shown, with the newest release's number
    put("build-cache/update/notes.txt", "== 1.3.8 (2026-12-12)\nIn short: one download.\n\n== 1.3.7.5\n- x\n");
    char top[64] = "";
    const char *notes = update_notes(top, sizeof top);
    CHECK(notes && !strcmp(top, "1.3.8"), "notes of 1.3.8: %s / %s", notes ? "text" : "none", top);
    CHECK(notes && strstr(notes, "In short: one download.") && strstr(notes, "== 1.3.7.5"), "the whole text");

    // notes that name only releases older than this build are stale: hidden (read again after a second)
    put("build-cache/update/notes.txt", "== 1.3.7 (2026-12-11)\nold\n");
    g_now_ns += 1500ull * 1000000ull;
    CHECK(update_notes(top, sizeof top) == NULL, "notes older than the build are hidden");
    put("build-cache/update/notes.txt", "not notes\n");
    g_now_ns += 1500ull * 1000000ull;
    CHECK(update_notes(top, sizeof top) == NULL, "a file without the header is ignored");

    // the first start after an in-game update: one check although auto_update is off, and the toast seconds later
    put("build-cache/update/status.json", "{\"format\": 1, \"state\": \"installing\", \"local\": \"1.3.7\", "
                                          "\"latest\": \"1.3.8\", \"time\": 1800000000}\n");
    UpdateStatus st;
    update_status(&st);
    // the rows show it as current: this build is the release the file waited for
    CHECK(st.installed && st.state == UPDATE_CURRENT, "installed %d state %d", st.installed, (int)st.state);
    if (!update_supported()) {
        printf("FAIL: update_supported needs build-kit/installer/selfupdate.py and its python\n");
        return 1;
    }
    update_boot();
    CHECK(g_spawns == 1 && !strcmp(g_spawned, "check"), "spawned %d: %s", g_spawns, g_spawned);
    tick_for(2000);
    CHECK(g_toast == -1, "no toast in the first seconds");
    tick_for(5000);
    CHECK(g_toast == UI_MENU_UPDATE_DONE_TOAST, "the toast after the update: %d", g_toast);
    g_toast = -1;
    tick_for(20000);
    CHECK(g_toast == -1, "the toast comes once");

    // with auto_update on, that start's check is the background download of anything newer
    g_auto = 1;
    g_spawns = 0;
    g_now_ns += 1000ull * 1000000ull;   // status.json read again
    update_boot();
    CHECK(g_spawns == 1 && !strcmp(g_spawned, "prepare"), "auto_update: spawned %d: %s", g_spawns, g_spawned);

    // an ordinary start (the status names an older staged release, or none): nothing with auto_update off
    g_auto = 0;
    g_spawns = 0;
    put("build-cache/update/status.json", "{\"format\": 1, \"state\": \"current\", \"local\": \"1.3.8\", "
                                          "\"latest\": \"1.3.8\", \"time\": 1800000000}\n");
    g_now_ns += 1000ull * 1000000ull;
    update_status(&st);
    CHECK(!st.installed, "a current status is no update");
    update_boot();
    CHECK(g_spawns == 0, "an ordinary start with auto_update off runs nothing: %d", g_spawns);

    // logs/update-fail.log: a command that died without a word is logged once, however often the rows read the file
    CHECK(fail_log() == NULL, "no failure log before a failure");
    put("build-cache/update/status.json", "{\"format\": 1, \"state\": \"downloading\", \"local\": \"1.3.8\", "
                                          "\"latest\": \"1.3.9\", \"done\": 10, \"size\": 99, "
                                          "\"time\": 1799990000}\n");
    for (int i = 0; i < 3; i++) {
        g_now_ns += 1000ull * 1000000ull;
        update_status(&st);
    }
    CHECK(st.state == UPDATE_ERROR, "a stale download is an error: %d", (int)st.state);
    char *log = fail_log();
    CHECK(log && count(log, "== 2026-12-18 12:00:00  download failed  (installed 1.3.8, latest 1.3.9)\n") == 1,
          "one entry for the dead download: %s", log ? log : "(none)");
    CHECK(log && strstr(log, "stopped while downloading (10 of 99 bytes)"), "its reason: %s", log ? log : "(none)");
    free(log);

    // an install the setup window started that left this build older: the install failed or was cancelled
    put("build-cache/update/status.json", "{\"format\": 1, \"state\": \"installing\", \"local\": \"1.3.8\", "
                                          "\"latest\": \"1.3.9\", \"time\": 1799999000}\n");
    g_now_ns += 1000ull * 1000000ull;
    update_status(&st);
    CHECK(st.state == UPDATE_READY, "an unfinished install is ready to try again: %d", (int)st.state);
    log = fail_log();
    CHECK(log && count(log, "  install failed  (") == 1 && strstr(log, "this game is still 1.3.8-custom+abc"),
          "the unfinished install: %s", log ? log : "(none)");
    free(log);

    // the install runs from the staged folder stage.txt names, and from setup when it names none or anything else
    static const char *const stages[][2] = {{"setup-2\n", "build-cache/update/setup-2"},
                                            {"setup-2", "build-cache/update/setup-2"},
                                            {"../../x\n", "build-cache/update/setup"},
                                            {"setup-22\n", "build-cache/update/setup"},
                                            {"", "build-cache/update/setup"}};
    for (size_t i = 0; i < sizeof stages / sizeof *stages; i++) {
        put("build-cache/update/stage.txt", stages[i][0]);
        g_spawn_root[0] = 0;
        CHECK(update_install_arm() && update_on_exit(), "the install starts (%d)", (int)i);
        CHECK(!strcmp(g_spawned, "apply") && !strcmp(g_spawn_root, stages[i][1]), "%s from %s, not %s", g_spawned,
              g_spawn_root, stages[i][1]);
    }

    // a command that did not start says why
    g_spawn_fails = 1;
    CHECK(!update_run("check"), "a refused spawn is no start");
    log = fail_log();
    CHECK(log && count(log, "  check failed  (") == 1 && strstr(log, "refused to start"), "the refused start: %s",
          log ? log : "(none)");
    free(log);

    printf(g_failed ? "update_notes_test: FAILED\n" : "update_notes_test: OK\n");
    return g_failed;
}
