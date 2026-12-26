// The TotK Companion: a window outside the game for saves, mods, the map and bug reports (installer/companion,
// docs/companion.md). The game only starts it; it holds no network code, reads nothing back and never waits.
//
// It runs with the setup's Python, the way update.c starts selfupdate: build-cache/rebuild.txt names the command of
// the setup's rebuild (installer/core/finishparts.py rebuild_command). On Windows and in a source build that is
// "<python> -c <boot> <release folder> ...": line 1 the Python (pythonw, so no console opens), line 4 the folder that
// holds installer/, both relative to the install folder for the build kit. The companion starts as
// "<python> -c BOOT <folder> --page <page> --install ." in the install folder. In the Linux AppImage rebuild.txt names
// the AppImage file and "--rebuild"; its AppRun starts the companion for "--companion" (tools/make_release_linux.py).
//
// A companion that already runs takes the page and the new process exits (installer/companion/instance.py), so
// pressing the row twice shows one window.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "companion.h"
#include "host.h"
#include "platform/platform.h"

#define BOOT "import os, runpy, sys; sys.path.insert(0, os.path.abspath(sys.argv.pop(1))); " \
             "runpy.run_module('installer.companion', run_name='__main__', alter_sys=True)"

typedef struct {
    char dir[PLAT_PATH_MAX];            // the install folder, with a trailing separator
    char python[PLAT_PATH_MAX + 64];    // Windows/source: the Python; AppImage: the AppImage file
    char root[PLAT_PATH_MAX];           // the folder with installer/ (as rebuild.txt has it); empty for the AppImage
    int appimage;
} Command;

static int find_command(Command *c) {
    memset(c, 0, sizeof *c);
    if (!plat_exe_path(c->dir, sizeof c->dir)) return 0;
    char *cut = plat_last_sep(c->dir);
    if (!cut) return 0;
    cut[1] = 0;
    char path[PLAT_PATH_MAX + 64];
    snprintf(path, sizeof path, "%sbuild-cache/rebuild.txt", c->dir);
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
    int ok = 0;
    if (k >= 2 && !strcmp(lines[1], "--rebuild")) {   // the AppImage
        c->appimage = 1;
        ok = snprintf(c->python, sizeof c->python, "%s", lines[0]) < (int)sizeof c->python;
    } else if (k >= 4 && !strcmp(lines[1], "-c")) {
        const char *at = plat_path_absolute(lines[0]) ? "" : c->dir;
        ok = snprintf(c->python, sizeof c->python, "%s%s", at, lines[0]) < (int)sizeof c->python &&
             snprintf(c->root, sizeof c->root, "%s", lines[3]) < (int)sizeof c->root;
    }
    free(text);
    if (!ok || !plat_file_exists(c->python)) return 0;
    if (c->appimage) return 1;
    const char *at = plat_path_absolute(c->root) ? "" : c->dir;
    snprintf(path, sizeof path, "%s%s/installer/companion/__main__.py", at, c->root);
    return plat_file_exists(path);
}

int companion_supported(void) {
    static int known = -1;
    if (known < 0) {
        Command c;
        known = find_command(&c);
    }
    return known;
}

// Same state folder as installer/companion/paths.py state_dir(): instance.json holds the running server's pid, port
// and token (installer/companion/instance.py). Checking the pid stays local and non-blocking.
static int instance_path(char *out, size_t cap) {
    char base[PLAT_PATH_MAX];
    if (plat_getenv("TOTK_COMPANION_HOME", base, sizeof base) && base[0])
        return snprintf(out, cap, "%s/instance.json", base) < (int)cap;
#ifdef _WIN32
    if (plat_getenv("LOCALAPPDATA", base, sizeof base) && base[0])
        return snprintf(out, cap, "%s/TotK Recomp/companion/instance.json", base) < (int)cap;
    if (plat_getenv("USERPROFILE", base, sizeof base) && base[0])
        return snprintf(out, cap, "%s/AppData/Local/TotK Recomp/companion/instance.json", base) < (int)cap;
#else
    if (plat_getenv("XDG_STATE_HOME", base, sizeof base) && base[0])
        return snprintf(out, cap, "%s/totk-recomp/companion/instance.json", base) < (int)cap;
    if (plat_getenv("HOME", base, sizeof base) && base[0])
        return snprintf(out, cap, "%s/.local/state/totk-recomp/companion/instance.json", base) < (int)cap;
#endif
    return 0;
}

int companion_running(void) {
    char path[PLAT_PATH_MAX + 64];
    if (!instance_path(path, sizeof path)) return 0;
    uint64_t n = 0;
    char *text = (char *)plat_file_read(path, &n);
    if (!text) return 0;
    uint32_t pid = 0;
    const char *p = strstr(text, "\"pid\"");
    if (p) {
        p += 5;
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        if (*p == ':') {
            p++;
            while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
            char *end = NULL;
            unsigned long v = strtoul(p, &end, 10);
            if (end > p && v > 0 && v <= 0xfffffffful) pid = (uint32_t)v;
        }
    }
    free(text);
    return pid ? plat_process_alive(pid) : 0;
}

int companion_open(const char *page) {
    Command c;
    if (!find_command(&c)) {
        rt_log("companion: no setup with the companion in build-cache/rebuild.txt");
        return 0;
    }
    int ok;
    if (c.appimage) {
        const char *argv[] = {c.python, "--companion", "--page", page, "--install", c.dir, NULL};
        ok = plat_spawn(argv, c.dir);
    } else {
        const char *argv[] = {c.python, "-c", BOOT, c.root, "--page", page, "--install", ".", NULL};
        ok = plat_spawn(argv, c.dir);
    }
    rt_log("companion: %s %s", page, ok ? "started" : "did not start");
    return ok;
}
