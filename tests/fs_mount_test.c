// Mounts and paths (runtime/fs_mount.c). Every path is also judged by a slow second reading of the rules, part by part.
#define T_HOST
#include "files_test.h"

#include "fs.h"
#include "fs_mount.h"
#include "platform/platform.h"

static int fits(const char *part, int host) {   // one part of a path
    static const char *const devices = "\\:*?\"<>|";
    size_t n = strlen(part);
    if (!n || !strcmp(part, ".") || !strcmp(part, "..")) return 0;
    if (!host) return !strchr(part, '\\');
    if (part[n - 1] == '.' || part[n - 1] == ' ') return 0;
    for (const char *c = part; *c; c++) if ((unsigned char)*c < 32 || strchr(devices, *c)) return 0;
    return 1;
}

static void paths(void) {
    static const struct { const char *path; int kind; uint32_t error; int slash; const char *name; } t[] = {
        {"rom:/a/b", FS_ROM, 0, 0, "a/b"}, {"rom://a/b", FS_ROM, 0, 0, "a/b"}, {"rom:///a", FS_ROM, 0, 0, "a"}, {"rom:/a/", FS_ROM, 0, 1, "a"},
        {"rom:/a//", FS_ROM, 0, 1, "a"}, {"rom:/", FS_ROM, 0, 0, ""}, {"rom://", FS_ROM, 0, 0, ""}, {"rom:", FS_ROM, FS_R_PATH_NOT_FOUND, 0, ""},
        {"rom:a", FS_ROM, FS_R_PATH_NOT_FOUND, 0, ""}, {"rom:/a//b", FS_ROM, FS_R_PATH_NOT_FOUND, 0, ""}, {"rom:/../a", FS_ROM, FS_R_PATH_NOT_FOUND, 0, ""},
        {"rom:/a\\b", FS_ROM, FS_R_PATH_NOT_FOUND, 0, ""}, {"rom:/a:b? .", FS_ROM, 0, 0, "a:b? ."}, {"rom:/a/..", FS_ROM, FS_R_PATH_NOT_FOUND, 0, ""},
        {"sav:/", FS_SAVE, 0, 0, ""}, {"sav:/a", FS_SAVE, 0, 0, "a"}, {"sav:/a/b/", FS_SAVE, 0, 1, "a/b"}, {"sav://a", FS_SAVE, FS_R_INVALID_PATH, 0, ""},
        {"sav://", FS_SAVE, FS_R_INVALID_PATH, 1, ""}, {"sav:/a//", FS_SAVE, FS_R_INVALID_PATH, 1, ""}, {"sav:", FS_SAVE, FS_R_INVALID_PATH, 0, ""},
        {"sav:a", FS_SAVE, FS_R_INVALID_PATH, 0, ""}, {"sav:/a/b:c", FS_SAVE, FS_R_INVALID_PATH, 0, ""}, {"sav:/.a", FS_SAVE, 0, 0, ".a"}, {"sav:/...", FS_SAVE, FS_R_INVALID_PATH, 0, ""},
        {"sav:/\xc3\xa9", FS_SAVE, 0, 0, "\xc3\xa9"}, {"sav:/a\x1f", FS_SAVE, FS_R_INVALID_PATH, 0, ""},
        {"Rom:/a", FS_NONE, FS_R_PATH_NOT_FOUND, 0, ""}, {"ro:/a", FS_NONE, FS_R_PATH_NOT_FOUND, 0, ""}, {"romx:/a", FS_NONE, FS_R_PATH_NOT_FOUND, 0, ""}, {":/a", FS_NONE, FS_R_PATH_NOT_FOUND, 0, ""},
        {"no:/a\\b", FS_NONE, FS_R_PATH_NOT_FOUND, 0, ""}, {"no:a", FS_NONE, FS_R_INVALID_PATH, 0, ""}, {"rom", FS_NONE, FS_R_INVALID_PATH, 0, ""}, {"", FS_NONE, FS_R_INVALID_PATH, 0, ""},
        {NULL, FS_NONE, FS_R_INVALID_PATH, 0, ""}, {"/rom:/a", FS_NONE, FS_R_PATH_NOT_FOUND, 0, ""},
    };
    for (size_t i = 0; i < sizeof t / sizeof *t; i++) {
        FsPlace at;
        char host[FS_PATH];
        fs_place(t[i].path, &at);
        CHECK(at.kind == t[i].kind && at.error == t[i].error && !strcmp(at.name, t[i].name) && (at.error || at.slash == t[i].slash), "%s: %d %x %d %s", t[i].path, at.kind, at.error, at.slash, at.name);
        snprintf(host, sizeof host, "%s%s%s", at.kind == FS_SAVE && !at.error ? "C:/dir/work" : "", at.kind == FS_SAVE && *t[i].name ? "/" : "", t[i].name);
        CHECK(!strcmp(at.path, host), "%s: %s, not %s", t[i].path, at.path, host);
    }
    static const char *const part[] = {"a", "Bc", "..", ".", "", "x.", "y ", " z", "q?", "r*", "<k", "k>", "m|", "\"", "s\\t", "u:v", "\t", "w.sav", "...", "é"};
    uint64_t seed = 9;
    int good = 0, bad = 0;
    for (int k = 0; k < 200000; k++) {
        char path[300] = "", name[300] = "";
        int rom = t_rand(&seed) % 2, n = 1 + t_rand(&seed) % 4, ok = 1, rom_ok = 1, more = rom ? t_rand(&seed) % 3 : 0, tail = t_rand(&seed) % 4 == 0;
        for (int i = 0; i < n; i++) {
            const char *p = part[t_rand(&seed) % (k % 3 ? 2 : sizeof part / sizeof *part)];
            if (!*p && (!i || i == n - 1)) p = "a";   // a '/' at the start or the end is the table's above
            ok &= fits(p, !rom), rom_ok &= fits(p, 0), strcat(name, i ? "/" : ""), strcat(name, p);
        }
        snprintf(path, sizeof path, "%s:%.*s%s%s", rom ? "rom" : "sav", 1 + more, "///", name, tail ? "/" : "");
        FsPlace at;
        fs_place(path, &at);
        CHECK((at.error == 0) == ok && (!ok || (!strcmp(at.name, name) && at.slash == tail)), "%s: %x %s", path, at.error, at.name);
        CHECK(fs_path_ok(name) == rom_ok, "fs_path_ok %s", name);
        good += ok, bad += !ok;
    }
    CHECK(good > 1000 && bad > 1000, "%d good, %d bad", good, bad);
    CHECK(!fs_path_ok("") && !fs_path_ok(NULL) && !fs_path_ok("/a") && !fs_path_ok("a/") && fs_path_ok("a/b"), "fs_path_ok");
    // the longest path that fits: the folder's 11 bytes, a '/', the name and the 0
    static char lng[FS_PATH + 100];
    for (int over = 0; over < 2; over++) {
        FsPlace at;
        strcpy(lng, "sav:/"), memset(lng + 5, 'n', FS_PATH), lng[5 + FS_PATH - 13 + over] = 0;
        at.path[FS_PATH - 1] = 'x';
        fs_place(lng, &at);
        CHECK(at.error == (over ? FS_R_INVALID_PATH : 0) && (over || strlen(at.path) == FS_PATH - 1), "%zu bytes: %x", strlen(lng), at.error);
        strcpy(lng, "rom:/"), memset(lng + 5, 'n', FS_PATH), lng[5 + FS_PATH - 1 + over] = 0;
        fs_place(lng, &at);
        CHECK(at.error == (over ? FS_R_PATH_NOT_FOUND : 0) && (over || strlen(at.name) == FS_PATH - 1), "in the RomFS, %zu bytes: %x", strlen(lng), at.error);
    }
}

static int kind(const char *name) { return fs_mount_kind(name, strlen(name)); }
static void mounts(void) {
    enum { BAD = 77 };
    char name[40];
    CHECK(!fs_mount_add("rom", FS_ROM, NULL, BAD) && strstr(t_log, "fs mount rom: -> RomFS"), "%s", t_log);
    CHECK(!fs_mount_add("rom", FS_ROM, NULL, BAD) && !fs_mount_add("mod", FS_ROM, NULL, BAD), "the RomFS again, and under another name");
    CHECK(!fs_mount_add("sav", FS_SAVE, "C:/dir/work", BAD) && strstr(t_log, "fs mount sav: -> C:/dir/work"), "%s", t_log);
    CHECK(fs_mount_add("sav", FS_SAVE, "D:/x", BAD) == FS_R_ALREADY_EXISTS && fs_mount_add("sav", FS_ROM, NULL, BAD) == FS_R_ALREADY_EXISTS && fs_mount_add("rom", FS_TEMP, "D:/x", BAD) == FS_R_ALREADY_EXISTS, "a name that is taken");
    static const char *const no[] = {NULL, "", "a:", "a/b", "12345678901234567890123456789012"};
    for (int i = 0; i < 5; i++) CHECK(fs_mount_add(no[i], FS_TEMP, "x", BAD) == BAD && fs_mount_add(no[i], FS_ROM, NULL, BAD) == BAD, "name %d", i);
    CHECK(fs_mount_add("..", FS_ROM, NULL, BAD) == BAD && fs_mount_add("a\\b", FS_ROM, NULL, BAD) == BAD, "names the RomFS refuses");
    CHECK(!fs_mount_add("1234567890123456789012345678901", FS_TEMP, "x", BAD) && kind("1234567890123456789012345678901") == FS_TEMP && fs_mount_remove("1234567890123456789012345678901") == FS_TEMP, "31 bytes");
    paths();
    CHECK(kind("rom") == FS_ROM && kind("sav") == FS_SAVE && !kind("sa") && !kind("save") && !kind("") && fs_mount_kind("sav:/x", 3) == FS_SAVE, "kinds");
    CHECK(fs_mount_remove("mod") == FS_ROM && !kind("mod") && fs_mount_remove("rom") == FS_ROM && kind("rom") == FS_ROM && fs_mount_remove("rom") == FS_ROM, "the game's RomFS stays");
    CHECK(fs_mount_remove("sav") == FS_SAVE && !fs_mount_remove("sav") && !fs_mount_remove(NULL) && !fs_mount_remove(""), "unmount");
    for (int round = 0; round < 3; round++) {   // all of the table, over and over
        for (int i = 1; i < FS_MOUNTS; i++) snprintf(name, sizeof name, "m%d", i), CHECK(!fs_mount_add(name, FS_CACHE, name, BAD), "mount %d", i);
        for (int i = 1; i < FS_MOUNTS; i++) {
            FsPlace a, b;
            snprintf(name, sizeof name, "m%d:/", i), fs_place(name, &a), fs_place("m1:/", &b);
            name[strlen(name) - 2] = 0;
            CHECK(!strcmp(a.path, name) && (a.mount == b.mount) == (i == 1), "%s is %s", name, a.path);
        }
        for (int i = 1; i < FS_MOUNTS; i++) snprintf(name, sizeof name, "m%d", i), CHECK(fs_mount_remove(name) == FS_CACHE, "unmount %d", i);
    }
}

// Mounts that come and go while others look: a path is on its mount's folder or on none.
static volatile int32_t over;
static void looker(void *arg) {
    int seen = 0;
    while (!plat_cas32(&over, 0, 0)) {
        FsPlace at;
        fs_place("go:/x", &at);
        CHECK(at.error == FS_R_PATH_NOT_FOUND || !strcmp(at.path, "/one/folder/x") || !strcmp(at.path, "/another/x"), "%s", at.path);
        seen += !at.error;
    }
    *(int *)arg = seen;
}
static void together(void) {
    PlatThread *t[4];
    int seen[4] = {0}, made = 0;
    for (int i = 0; i < 4; i++) t[i] = plat_thread_new(looker, &seen[i], "look");
    for (int k = 0; k < 3000; k++) {
        *t_log = 0;
        made += !fs_mount_add("go", FS_TEMP, k % 2 ? "/one/folder" : "/another", 1);
        if (k % 64 == 0) plat_sleep_ms(1);
        made += fs_mount_remove("go") == FS_TEMP;
    }
    plat_xchg32(&over, 1);
    for (int i = 0; i < 4; i++) plat_thread_join(t[i]);
    CHECK(made == 6000 && seen[0] + seen[1] + seen[2] + seen[3] > 100, "%d mounts, %d paths", made, seen[0] + seen[1] + seen[2] + seen[3]);
}

int main(void) {
    mounts();
    together();
    return t_result("mounts and paths");
}
