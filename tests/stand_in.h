// The runtime around a few of its files, for checks that run them on a folder of made up files without the game. Files
// are the folder's own; everything said, switched, written or started goes to stdout, for a Python check to compare.
//   settings.txt "<key> <value>" a line; sets.txt the names of the patch sets; picks.txt "<offset> <set> <set> ..." the
//   places in the code that several sets patch; exefs/main starts like an NSO; game/ stands for the install
#pragma once
#include <dirent.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "cfg.h"
#include "host.h"
#include "mods.h"
#include "platform/platform.h"

#pragma clang diagnostic ignored "-Wunused-function"

static char root[512];
static FILE *open_in(const char *name) {
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", root, name);
    return fopen(path, "rb");
}

// What is said, without the folder of this run and with one kind of separator
static void say(const char *fmt, ...) {
    char line[4096];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    for (char *p = line; *p; p++) if (*p == '\\') *p = '/';
    for (char *p; (p = strstr(line, root));) memmove(p, p + strlen(root), strlen(p + strlen(root)) + 1);
    puts(line);
}

// ---- settings
typedef struct { char key[64], *value; } Setting;
static Setting settings[256];
static int settings_n;
static char *setting_line(FILE *f) {   // without its end; NULL at the end of the file
    static char line[65536];
    if (!f || !fgets(line, sizeof line, f)) return NULL;
    line[strcspn(line, "\r\n")] = 0;
    return line;
}
static void setting_put(const char *key, const char *value) {
    int i = 0;
    while (i < settings_n && strcmp(settings[i].key, key)) i++;
    if (i == settings_n) snprintf(settings[settings_n++].key, 64, "%s", key);
    free(settings[i].value);
    settings[i].value = strdup(value);
}
const char *cfg_get(const char *key) {
    for (int i = 0; i < settings_n; i++) if (!strcmp(settings[i].key, key)) return settings[i].value;
    return NULL;
}
const char *cfg_value(const char *key) { const char *v = cfg_get(key); return v ? v : ""; }
void cfg_set(const char *key, const char *value) { say("setting %s = %s", key, value); setting_put(key, value); }
const RtConfig *rt_config(void) {
    static RtConfig c;
    static char exefs[600];
    snprintf(exefs, sizeof exefs, "%s/exefs", root);
    c.exefs = exefs;
    c.seconds = atoi(cfg_value("seconds"));
    return &c;
}

// ---- the patch sets
static char sets[256][64];
static int sets_n, set_on[256], set_rank[256];
int rt_patch_set(const char *name) {
    for (int i = 0; i < sets_n; i++) if (!strcmp(sets[i], name)) return i;
    return -1;
}
const char *rt_patch_name(int set) { return set >= 0 && set < sets_n ? sets[set] : NULL; }
void rt_patch_rank(int set, int rank) { set_rank[set] = rank + 1; say("patch set %s is number %d", sets[set], rank); }
int rt_patch_enabled(int set) { return set_on[set]; }
void rt_patch_switch(int set, int on) { set_on[set] = on; say("patch set %s %d", sets[set], on); }

static RtPatchPick picks[64];
static int picks_n;
void rt_patch_picks(void) {}
int rt_patch_pick_count(void) { return picks_n; }
const RtPatchPick *rt_patch_pick_at(int i) { return i >= 0 && i < picks_n ? &picks[i] : NULL; }
int rt_patch_pick_winner(int i) {
    int won = -1, best = 1 << 30;
    for (int k = 0; k < picks[i].nsets; k++) {
        int set = picks[i].sets[k], rank = set_rank[set] ? set_rank[set] : 1 << 20;
        if (set_on[set] && rank <= best) won = k, best = rank;
    }
    return won;
}

// ---- the system
int plat_exe_path(char *out, size_t cap) { return snprintf(out, cap, "%s/game/totk.exe", root) < (int)cap; }
PlatFile *plat_file_open(const char *path) { return (PlatFile *)fopen(path, "rb"); }
void plat_file_close(PlatFile *f) { fclose((FILE *)f); }
int64_t plat_file_pread(PlatFile *f, void *buf, uint32_t n, uint64_t off) {
    fseek((FILE *)f, (long)off, SEEK_SET);
    return (int64_t)fread(buf, 1, n, (FILE *)f);
}
uint8_t *plat_file_read(const char *path, uint64_t *size) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    size_t n = (size_t)ftell(f);
    rewind(f);
    uint8_t *p = malloc(n + 1);
    n = fread(p, 1, n, f);
    p[n] = 0, fclose(f);
    if (size) *size = n;
    return p;
}
int plat_file_write(const char *path, const void *data, size_t n) {
    say("write %s: %.*s", path, (int)n, (const char *)data);
    FILE *f = fopen(path, "wb");
    int ok = f && fwrite(data, 1, n, f) == n;
    if (f) fclose(f);
    return ok;
}
int plat_file_exists(const char *path) { struct stat st; return !stat(path, &st); }
int plat_fs_unlink(const char *path) { say("unlink %s", path); return remove(path) ? PLAT_FS_ERROR : PLAT_FS_OK; }
int plat_fs_list(const char *dir, int (*cb)(const char *, int, uint64_t, void *), void *ctx) {
    DIR *d = opendir(dir);
    if (!d) return PLAT_FS_ERROR;
    for (struct dirent *e; (e = readdir(d));) {
        char path[1024];
        struct stat st;
        snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") || stat(path, &st)) continue;
        if (!cb(e->d_name, S_ISDIR(st.st_mode) ? PLAT_FS_DIR : PLAT_FS_FILE, (uint64_t)st.st_size, ctx)) break;
    }
    closedir(d);
    return PLAT_FS_OK;
}
int plat_spawn(const char *const *argv, const char *cwd) {
    for (int i = 0; argv[i]; i++) say("start %d: %s", i, argv[i]);
    say("start in %s", cwd);
    return atoi(cfg_value("spawns"));
}
int plat_dir_exists(const char *path) { struct stat st; return !stat(path, &st) && S_ISDIR(st.st_mode); }
int64_t plat_file_size(const char *path) { struct stat st; return stat(path, &st) ? -1 : (int64_t)st.st_size; }
_Noreturn void plat_exit(int code) { say("the game ends with %d", code); exit(code); }
void prof_write(void) { say("profile written"); }
void rt_log(const char *fmt, ...) {
    char line[4096];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    say("log: %s", line);
}
void rt_fatal(const char *fmt, ...) { say("fatal: %s", fmt); exit(3); }

static uint32_t sum(const uint8_t *p, size_t n) {
    uint32_t h = 7;
    while (n--) h = h * 31 + *p++;
    return h;
}

static void stand_in(const char *folder) {
    snprintf(root, sizeof root, "%s", folder);
    for (char *p = root; *p; p++) if (*p == '\\') *p = '/';
    FILE *f = open_in("settings.txt");
    for (char *line; (line = setting_line(f));) {
        char *value = strchr(line, ' ');
        if (value) *value++ = 0, setting_put(line, value);
    }
    if (f) fclose(f);
    f = open_in("sets.txt");
    while (f && sets_n < 256 && fscanf(f, "%63s", sets[sets_n]) == 1) sets_n++;
    if (f) fclose(f);
    f = open_in("picks.txt");
    for (char *line; (line = setting_line(f));) {
        int16_t *at = malloc(64 * sizeof *at);
        char *end;
        RtPatchPick *p = &picks[picks_n++];
        *p = (RtPatchPick){"main", (uint32_t)strtoul(line, &end, 16), at, 0};
        for (char *name = strtok(end, " "); name; name = strtok(NULL, " ")) at[p->nsets++] = (int16_t)rt_patch_set(name);
    }
    if (f) fclose(f);
}
