// In-game updates: the General tab's Updates rows (ui/menu.cpp rows_updates) and the automatic update at start.
//
// The work is installer/selfupdate.py's, run with the setup's Python that build-cache/rebuild.txt names, as the
// rebuild for mods (mods_rebuild.c mods_rebuild_start) and the layout generator (rom_folders.c find_tool) run it: line 1 the
// Python (pythonw on Windows, so no console opens), line 4 the setup's folder, both relative to the install folder for
// the build kit (installer/layout.py). "check" asks GitHub for the latest release; "prepare" also downloads its small
// update zip and stages it in build-cache/update/setup, a copy of the build kit with the zip unpacked over it; "apply"
// waits until this process has exited and starts that staged setup's window in its rebuild mode, which installs the
// release and starts the game again. Each writes what it is doing to build-cache/update/status.json, which
// update_status reads; the game never waits for one. The commands are detached child processes (plat_spawn), so a
// download goes on when the game closes.
//
// auto_update = 1 (off by default: it downloads from the internet and rebuilds the game): every start that is not a
// scripted run first reads status.json. A release an earlier start staged that is newer than this build is installed
// now: the game exits for it before the window opens, as for a mods rebuild. Otherwise "prepare" runs in the
// background, and a toast says when its release is ready for the next start. build-cache/update/apply.skip holds the
// version a start already tried to install, so a failed or cancelled install does not start again at every start;
// Install now in the menu clears it and tries again.
//
// What's new: the check writes build-cache/update/notes.txt with the changes of every release since the installed one
// (selfupdate.py write_notes), and the Updates rows show it (update_notes). The first start after an in-game update
// (status.json still names the release it staged, update_status's installed) runs a check at once, auto_update or
// not, so a kit whose old selfupdate.py wrote no notes gets them now and the file says "current" again; a toast a few
// seconds into the start says where to read them.
//
// Failures: logs/update-fail.log in the install folder (beside totk.log) keeps why each update failed, with the time,
// where selfupdate.py writes its own (log_failure: the reason and any traceback). This file adds the failures only the
// game sees (update_fail_log): a command that did not start, one that died without writing its end, and an install
// that the setup window never finished. The Updates row's note names the file.
//
// A source build or the Linux AppImage has no build kit: selfupdate.py answers "unsupported" and the rows say so.
//
// Under RecompLauncher (RECOMPLAUNCHER=1, which it sets for the game and its setup step) none of this runs: the launcher
// installs every release itself and tracks the version it installed, so an update from the game would replace files
// under it. update_supported answers 0, update_boot does nothing and the rows say the launcher keeps the game current.
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "cfg.h"
#include "host.h"
#include "platform/platform.h"
#include "ui_text.h"
#include "update.h"

#define UPDATE_DIR "build-cache/update"
// installer/core/finishparts.py rebuild_command with installer.selfupdate: puts the release folder (the argument after -c, made
// absolute) on sys.path and runs the module with the rest, which needs no ._pth entry for the package.
#define BOOT "import os, runpy, sys; sys.path.insert(0, os.path.abspath(sys.argv.pop(1))); " \
             "runpy.run_module('installer.selfupdate', run_name='__main__', alter_sys=True)"
#define FAIL_LOG "logs/update-fail.log"   // installer/selfupdate.py FAIL_LOG
#define FAIL_LOG_MAX (256 * 1024)          // selfupdate.py FAIL_LOG_MAX: past it the oldest half goes
#define STALE_SECONDS 60   // a command that has not written its status this long has died (killed, power off)

static PlatMutex g_lock = PLAT_MUTEX_INIT;
static UpdateStatus g_status;
static uint64_t g_next_read_ms;
static int g_install;            // update_install_arm: the window's close starts "apply"
static int g_watch;              // a "prepare" this process started: update_tick toasts when it is ready
static uint64_t g_watch_next_ms, g_watch_since;
static int g_updated;            // update_boot: this is the first start after an in-game update; update_tick toasts
static uint64_t g_updated_at_ms;
static uint64_t g_logged_written;   // read_status: the status.json (by its time) whose silent end is already logged

// The install folder, with a trailing separator.
static int install_dir(char *out, size_t cap) {
    if (!plat_exe_path(out, cap)) return 0;
    char *cut = plat_last_sep(out);
    if (!cut) return 0;
    cut[1] = 0;
    return 1;
}

// The Python and the release folder of build-cache/rebuild.txt, absolute, when the folder holds
// installer/selfupdate.py. The folder stays as written (relative for the build kit): the commands start in dir.
static int kit_tools(const char *dir, char *python, size_t pcap, char *root, size_t rcap) {
    char path[PLAT_PATH_MAX + 64];
    snprintf(path, sizeof path, "%sbuild-cache/rebuild.txt", dir);
    uint64_t n = 0;
    char *text = (char *)plat_file_read(path, &n);
    if (!text) return 0;
    char *lines[5] = {0};
    int k = 0;
    for (char *p = text; k < 5 && p < text + n;) {
        char *e = memchr(p, '\n', (size_t)(text + n - p));
        if (!e) e = text + n;
        if (e > p && e[-1] == '\r') e[-1] = 0;
        *e = 0;
        lines[k++] = p;
        p = e + 1;
    }
    int ok = k >= 4 && !strcmp(lines[1], "-c");
    if (ok) {
        const char *at0 = plat_path_absolute(lines[0]) ? "" : dir;
        ok = snprintf(python, pcap, "%s%s", at0, lines[0]) < (int)pcap && snprintf(root, rcap, "%s", lines[3]) < (int)rcap;
    }
    free(text);
    if (!ok || !plat_file_exists(python)) return 0;
    const char *at = plat_path_absolute(root) ? "" : dir;
    snprintf(path, sizeof path, "%s%s/installer/selfupdate.py", at, root);
    return plat_file_exists(path);
}

// ---- the failure log

// One entry in logs/update-fail.log, as selfupdate.py log_failure writes them: "== <time>  <step> failed  (installed
// <local>, latest <latest>)" and the reason indented below. The file is read and written whole (it is small and
// capped): the platform layer appends only to files it truncates first. Also goes to totk.log.
static void update_fail_log(const char *step, const char *local, const char *latest, const char *fmt, ...) {
    static PlatMutex lock = PLAT_MUTEX_INIT;
    char reason[512], entry[768], dir[PLAT_PATH_MAX], path[PLAT_PATH_MAX + 64];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(reason, sizeof reason, fmt, ap);
    va_end(ap);
    rt_log("update: %s failed: %s", step, reason);
    struct tm t;
    plat_local_time(&t);
    int n = snprintf(entry, sizeof entry, "== %04d-%02d-%02d %02d:%02d:%02d  %s failed", t.tm_year + 1900, t.tm_mon + 1,
                     t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec, step);
    if ((local && local[0]) || (latest && latest[0]))
        n += snprintf(entry + n, sizeof entry - (size_t)n, "  (installed %s, latest %s)",
                      local && local[0] ? local : "?", latest && latest[0] ? latest : "?");
    if (n < (int)sizeof entry) snprintf(entry + n, sizeof entry - (size_t)n, "\n   %s\n", reason);
    if (!install_dir(dir, sizeof dir)) return;
    snprintf(path, sizeof path, "%slogs", dir);
    plat_mutex_lock(&lock);
    plat_file_mkdir_p(path);
    snprintf(path, sizeof path, "%s" FAIL_LOG, dir);
    uint64_t old_n = 0;
    char *old = (char *)plat_file_read(path, &old_n);
    size_t add = strlen(entry), keep_from = 0;
    if (old && old_n + add > FAIL_LOG_MAX) {   // drop the oldest half, whole entries only
        keep_from = (size_t)old_n;
        for (size_t i = (size_t)old_n / 2; i + 3 < old_n; i++)
            if (old[i] == '\n' && !memcmp(old + i + 1, "== ", 3)) {
                keep_from = i + 1;
                break;
            }
    }
    size_t kept = old ? (size_t)old_n - keep_from : 0;
    char *all = (char *)malloc(kept + add);
    if (all) {
        if (kept) memcpy(all, old + keep_from, kept);
        memcpy(all + kept, entry, add);
        plat_file_write(path, all, kept + add);
        free(all);
    }
    free(old);
    plat_mutex_unlock(&lock);
}

// Whether the silent end of the status.json written at `written` is logged already, by this start or an earlier
// one (build-cache/update/fail-logged holds its time): the file stays as it is until the next command, and each start
// would log the same failure again. Marks it logged when not.
static int logged_once(uint64_t written) {
    if (g_logged_written == written) return 1;
    g_logged_written = written;
    char dir[PLAT_PATH_MAX], path[PLAT_PATH_MAX + 64], text[24];
    if (!install_dir(dir, sizeof dir)) return 0;
    snprintf(path, sizeof path, "%s" UPDATE_DIR "/fail-logged", dir);
    uint64_t n = 0;
    char *old = (char *)plat_file_read(path, &n);
    int same = 0;
    if (old && n < sizeof text) {
        memcpy(text, old, (size_t)n);
        text[n] = 0;
        same = strtoull(text, NULL, 10) == written;
    }
    free(old);
    if (same) return 1;
    snprintf(text, sizeof text, "%llu", (unsigned long long)written);
    plat_file_write(path, text, strlen(text));
    return 0;
}

int update_launcher_managed(void) {
    const char *v = getenv("RECOMPLAUNCHER");
    return v && !strcmp(v, "1");
}

int update_supported(void) {
    static int known = -1;
    if (known < 0) {
        char dir[PLAT_PATH_MAX], python[PLAT_PATH_MAX + 64], root[PLAT_PATH_MAX];
        known = !update_launcher_managed() && install_dir(dir, sizeof dir) &&
                kit_tools(dir, python, sizeof python, root, sizeof root);
    }
    return known;
}

// ---- status.json
// selfupdate.py writes it with json.dumps(ensure_ascii=True): one object of strings and numbers, "key": value.

static const char *json_value(const char *text, const char *key) {
    char pat[48];
    snprintf(pat, sizeof pat, "\"%s\"", key);
    const char *p = strstr(text, pat);
    if (!p) return NULL;
    p += strlen(pat);
    while (*p == ' ') p++;
    if (*p++ != ':') return NULL;
    while (*p == ' ') p++;
    return p;
}

static void json_str(const char *text, const char *key, char *out, size_t cap) {
    out[0] = 0;
    const char *p = json_value(text, key);
    if (!p || *p++ != '"' || !cap) return;
    size_t n = 0;
    for (; *p && *p != '"'; p++) {
        char c = *p;
        if (c == '\\' && p[1]) {
            c = *++p;
            if (c == 'u') {   // non-ASCII text: shown as '?', the rest of the line stays readable
                for (int i = 0; i < 4 && p[1]; i++) p++;
                c = '?';
            } else if (c == 'n' || c == 't' || c == 'r') {
                c = ' ';
            }
        }
        if (n + 1 < cap) out[n++] = c;
    }
    out[n] = 0;
}

static uint64_t json_num(const char *text, const char *key) {
    const char *p = json_value(text, key);
    return p ? strtoull(p, NULL, 10) : 0;
}

static UpdateState state_of(const char *s) {
    static const char *const names[] = {"", "checking", "current", "available", "downloading", "staging", "ready",
                                        "installing", "error", "unsupported"};
    for (int i = 1; i < (int)(sizeof names / sizeof *names); i++)
        if (!strcmp(s, names[i])) return (UpdateState)i;
    return UPDATE_NONE;
}

// The numbers of a version ("v1.3.6", "1.3.5.2-custom+b2bd0848"): installer/updatecheck.py version_tuple.
static int version_parts(const char *s, long out[8]) {
    while (*s && (*s < '0' || *s > '9')) s++;
    int n = 0;
    while (n < 8 && *s >= '0' && *s <= '9') {
        out[n++] = strtol(s, (char **)&s, 10);
        if (*s != '.' || s[1] < '0' || s[1] > '9') break;
        s++;
    }
    return n;
}

static int version_newer(const char *remote, const char *local) {
    long a[8], b[8];
    int na = version_parts(remote, a), nb = version_parts(local, b);
    if (!na || !nb) return 0;
    for (int i = 0; i < na || i < nb; i++) {
        long x = i < na ? a[i] : -1, y = i < nb ? b[i] : -1;   // (1, 3, 6) > (1, 3): a longer tuple is newer
        if (x != y) return x > y;
    }
    return 0;
}

static int version_same(const char *a, const char *b) {
    long x[8], y[8];
    return version_parts(a, x) && version_parts(b, y) && !version_newer(a, b) && !version_newer(b, a);
}

static void read_status(UpdateStatus *st) {
    memset(st, 0, sizeof *st);
    char dir[PLAT_PATH_MAX], path[PLAT_PATH_MAX + 64];
    if (!install_dir(dir, sizeof dir)) return;
    snprintf(path, sizeof path, "%s" UPDATE_DIR "/status.json", dir);
    uint64_t n = 0;
    char *raw = (char *)plat_file_read(path, &n);
    if (!raw) return;
    char *text = (char *)malloc(n + 1);
    if (text) {
        memcpy(text, raw, n);
        text[n] = 0;
        char state[24];
        json_str(text, "state", state, sizeof state);
        st->state = state_of(state);
        json_str(text, "local", st->local, sizeof st->local);
        json_str(text, "latest", st->latest, sizeof st->latest);
        json_str(text, "url", st->url, sizeof st->url);
        json_str(text, "error", st->error, sizeof st->error);
        st->done = json_num(text, "done");
        st->size = json_num(text, "size");
        st->full_only = json_num(text, "full_only") != 0;
        uint64_t written = st->written = json_num(text, "time"), now = plat_unix_time_ns() / 1000000000ull;
        int busy = st->state == UPDATE_CHECKING || st->state == UPDATE_DOWNLOADING || st->state == UPDATE_STAGING;
        st->running = busy && written + STALE_SECONDS >= now;
        if (busy && !st->running) {   // the command died: the rows offer the check again
            if (!logged_once(written)) {
                update_fail_log(st->state == UPDATE_CHECKING ? "check" : "download", st->local, st->latest,
                                "the updater stopped while %s (%llu of %llu bytes) and wrote nothing since: it was "
                                "closed, crashed or lost power before it could say why",
                                st->state == UPDATE_CHECKING ? "checking" : st->state == UPDATE_STAGING
                                    ? "staging the setup" : "downloading",
                                (unsigned long long)st->done, (unsigned long long)st->size);
            }
            st->state = UPDATE_ERROR;
            snprintf(st->error, sizeof st->error, "the last check or download stopped before it finished");
        }
        if (strncmp(st->url, "https://", 8)) st->url[0] = 0;   // only a web page is ever opened
        // The file outlives the install it describes until the next check: once this build is that release, it is
        // current; "installing" seen from a running game that is still older is an install that failed or was
        // cancelled, and its staged setup is still there to try again.
        int waiting = st->state == UPDATE_AVAILABLE || st->state == UPDATE_READY || st->state == UPDATE_INSTALLING;
        st->installed = (st->state == UPDATE_READY || st->state == UPDATE_INSTALLING) && version_same(st->latest,
                                                                                                    rt_port_version);
        if (waiting && !version_newer(st->latest, rt_port_version)) {
            st->state = UPDATE_CURRENT;
            st->full_only = 0;
            st->error[0] = 0;
        } else if (st->state == UPDATE_INSTALLING) {
            if (!logged_once(written)) {   // the setup window logs its own failures; this catches the rest
                update_fail_log("install", rt_port_version, st->latest,
                                "the setup window started to install %s, but this game is still %s: the install "
                                "failed, was cancelled or was closed (its reason, when it had one, is the entry above)",
                                st->latest, rt_port_version);
            }
            st->state = UPDATE_READY;
        }
        free(text);
    }
    free(raw);
}

void update_status(UpdateStatus *out) {
    plat_mutex_lock(&g_lock);
    uint64_t now = plat_now_ms();
    if (now >= g_next_read_ms) {
        read_status(&g_status);
        g_next_read_ms = now + 500;
    }
    *out = g_status;
    plat_mutex_unlock(&g_lock);
}

// ---- commands

// The staged setup's folder in build-cache/update: "setup", or the "setup-2" to "setup-9" stage.txt names when an
// earlier update left a setup folder that cannot be deleted (selfupdate.py new_stage).
static void stage_name(const char *dir, char out[16]) {
    char path[PLAT_PATH_MAX + 64];
    snprintf(out, 16, "setup");
    snprintf(path, sizeof path, "%s" UPDATE_DIR "/stage.txt", dir);
    uint64_t n = 0;
    char *text = (char *)plat_file_read(path, &n);
    if (text && n >= 7 && !memcmp(text, "setup-", 6) && text[6] >= '2' && text[6] <= '9' &&
        (n == 7 || text[7] == '\n' || text[7] == '\r'))
        snprintf(out, 16, "setup-%c", text[6]);
    free(text);
}

static int spawn_command(const char *command, int pid) {
    char dir[PLAT_PATH_MAX], python[PLAT_PATH_MAX + 64], root[PLAT_PATH_MAX], pid_text[16];
    const char *step = pid ? "install" : !strcmp(command, "check") ? "check" : "download";
    if (!install_dir(dir, sizeof dir)) {
        update_fail_log(step, rt_port_version, NULL, "the game could not find its own folder to run the updater in");
        return 0;
    }
    if (pid) {   // apply runs from the staged setup: the kit step replaces the kit's folder, Python and all
        char stage[16];
        stage_name(dir, stage);
        snprintf(root, sizeof root, UPDATE_DIR "/%s", stage);
        snprintf(python, sizeof python, "%s%s/python/pythonw.exe", dir, root);
        if (!plat_file_exists(python)) snprintf(python, sizeof python, "%s%s/python/python.exe", dir, root);
        if (!plat_file_exists(python)) {
            update_fail_log(step, rt_port_version, NULL, "the staged update in %s has no python/python.exe: "
                            "it was removed or never finished staging; Check for updates downloads it again", root);
            return 0;
        }
    } else if (!kit_tools(dir, python, sizeof python, root, sizeof root)) {
        update_fail_log(step, rt_port_version, NULL, "build-cache/rebuild.txt does not name a Python and a setup "
                        "folder with installer/selfupdate.py that exist; running the setup on this folder again "
                        "repairs it");
        return 0;
    }
    snprintf(pid_text, sizeof pid_text, "%d", pid);
    const char *argv[] = {python, "-c", BOOT, root, command, "--dest", ".", pid ? "--pid" : NULL, pid_text, NULL};
    int ok = plat_spawn(argv, dir);
    if (ok) rt_log("update: %s started", command);
    else update_fail_log(step, rt_port_version, NULL, "Windows refused to start %s for \"%s\" (antivirus, or the "
                         "file is blocked or in use)", python, command);
    if (ok) {
        plat_mutex_lock(&g_lock);
        g_next_read_ms = 0;   // the rows show the command's first status at once
        plat_mutex_unlock(&g_lock);
    }
    return ok;
}

int update_run(const char *command) {
    if (!update_supported()) return 0;
    int ok = spawn_command(command, 0);
    if (ok && !strcmp(command, "prepare")) {
        g_watch = 1;
        g_watch_next_ms = plat_now_ms() + 2000;
        g_watch_since = plat_unix_time_ns() / 1000000000ull;
    }
    return ok;
}

static void skip_path(char *out, size_t cap) {
    char dir[PLAT_PATH_MAX];
    if (install_dir(dir, sizeof dir)) snprintf(out, cap, "%s" UPDATE_DIR "/apply.skip", dir);
    else out[0] = 0;
}

int update_install_arm(void) {
    UpdateStatus st;
    update_status(&st);
    if (st.state != UPDATE_READY) return 0;
    char path[PLAT_PATH_MAX + 64];
    skip_path(path, sizeof path);
    if (path[0]) plat_fs_unlink(path);   // asked for in the menu: tried again whatever a start tried before
    g_install = 1;
    rt_log("update: %s installs when the game closes", st.latest);
    return 1;
}

int update_on_exit(void) {
    if (!g_install) return 0;
    g_install = 0;
    return spawn_command("apply", (int)plat_process_id());
}

void update_boot(void) {
    const RtConfig *rc = rt_config();
    if (rc->seconds || rc->boot || rc->shot) return;
    int on = cfg_bool("TOTK_AUTO_UPDATE");
    if (update_launcher_managed()) {
        if (on) rt_log("update: auto_update is on, but RecompLauncher installs the releases of this game; left to it");
        return;
    }
    if (!update_supported()) {
        if (on) rt_log("update: auto_update is on, but this install has no setup build kit to update with");
        return;
    }
    UpdateStatus st;
    update_status(&st);
    if (st.installed) {   // the first start after an in-game update: its notes, and the file current again
        rt_log("update: %s was installed from the game; checking for its notes", st.latest);
        g_updated = 1;
        update_run(on ? "prepare" : "check");
        return;
    }
    if (!on) return;
    if (st.state == UPDATE_READY && version_newer(st.latest, rt_port_version)) {
        char path[PLAT_PATH_MAX + 64], skip[64] = "";
        skip_path(path, sizeof path);
        uint64_t n = 0;
        char *old = path[0] ? (char *)plat_file_read(path, &n) : NULL;
        if (old) snprintf(skip, sizeof skip, "%.*s", (int)(n < sizeof skip ? n : sizeof skip - 1), old);
        free(old);
        if (strcmp(skip, st.latest) != 0 && path[0] && plat_file_write(path, st.latest, strlen(st.latest))) {
            rt_log("update: installing %s, staged by an earlier start; the setup starts the game again", st.latest);
            if (spawn_command("apply", (int)plat_process_id())) {
                prof_write();   // plat_exit runs no atexit handlers
                plat_exit(0);
            }
            plat_fs_unlink(path);   // it never started: the next start tries again
            rt_log("update: the install did not start; the game starts with the code it has");
            return;
        }
        rt_log("update: %s is staged, but its last install failed or was cancelled; Install now in the menu tries "
               "again", st.latest);
        return;
    }
    if (!st.running) update_run("prepare");
}

void update_tick(void) {
    uint64_t now = plat_now_ms();
    if (g_updated) {   // a few seconds in, so the toast is not lost while the first frames are still loading
        if (!g_updated_at_ms) g_updated_at_ms = now + 5000;
        else if (now >= g_updated_at_ms) {
            g_updated = 0;
            menu_toast(UI_MENU_UPDATE_DONE_TOAST, 10000);
        }
    }
    if (!g_watch) return;
    if (now < g_watch_next_ms) return;
    g_watch_next_ms = now + 2000;
    UpdateStatus st;
    update_status(&st);
    // the file of an earlier command until this one writes its own (one that found the lock taken writes none: the
    // other's answer counts then, and it is no older than a minute)
    if (st.written + STALE_SECONDS < g_watch_since) return;
    if (st.running || st.state == UPDATE_CHECKING || st.state == UPDATE_NONE) return;
    g_watch = 0;
    if (st.state == UPDATE_READY) menu_toast(UI_MENU_UPDATE_READY_TOAST, 6000);
}

// ---- release notes

#define NOTES_CAP (64 * 1024)   // selfupdate.py NOTES_MAX is 48 KiB; the rest is room for one long last entry
static char g_notes[NOTES_CAP + 1];
static char g_notes_top[64];
static uint64_t g_notes_next_ms;
static int g_notes_ok;

const char *update_notes(char *top, size_t cap) {
    uint64_t now = plat_now_ms();
    if (now >= g_notes_next_ms) {
        g_notes_next_ms = now + 1000;
        g_notes_ok = 0;
        char dir[PLAT_PATH_MAX], path[PLAT_PATH_MAX + 64];
        uint64_t n = 0;
        char *text = NULL;
        if (install_dir(dir, sizeof dir)) {
            snprintf(path, sizeof path, "%s" UPDATE_DIR "/notes.txt", dir);
            text = (char *)plat_file_read(path, &n);
        }
        if (text && n > 3 && !memcmp(text, "== ", 3)) {
            if (n > NOTES_CAP) {   // cut at a line end, so no UTF-8 character is split
                n = NOTES_CAP;
                while (n && text[n - 1] != '\n') n--;
            }
            memcpy(g_notes, text, n);
            g_notes[n] = 0;
            size_t k = 0;   // "== 1.3.8 (2026-12-12)": the newest release's number
            for (const char *p = g_notes + 3; *p && !strchr(" \r\n", *p) && k + 1 < sizeof g_notes_top; p++)
                g_notes_top[k++] = *p;
            g_notes_top[k] = 0;
            g_notes_ok = k && !version_newer(rt_port_version, g_notes_top);
        }
        free(text);
    }
    if (!g_notes_ok) return NULL;
    if (top && cap) snprintf(top, cap, "%s", g_notes_top);
    return g_notes;
}
