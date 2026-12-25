// Stress test of the platform layer's files and folders. Usage and exit codes as platform_sync_test.c;
// tests/platform_test.py runs it, also with planted faults. It works in a folder of its own that it makes in the current
// one and removes at the end.
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#define pclose _pclose
#else
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "platform.h"

static double secs = 1.0;
static const char *now_running = "start", *self_path;
static volatile int64_t progress;
static volatile int32_t failures, stop;

#define CHECK(ok, ...) do { \
    if (!(ok) && plat_inc32(&failures) <= 20) { printf("FAIL %s: ", now_running); printf(__VA_ARGS__); puts(""); fflush(stdout); } \
} while (0)

static void watchdog(void *arg) {
    (void)arg;
    int64_t seen = -1;
    for (int still = 0;;) {
        plat_sleep_ms(500);
        int64_t p = plat_add64(&progress, 0);
        still = p == seen ? still + 1 : 0;
        seen = p;
        if (still >= 10) {
            printf("HANG %s: no progress for 5 s\n", now_running);
            fflush(stdout);
            plat_exit(3);
        }
    }
}

enum { GROUP = 6 };
static uint64_t rnd(uint64_t *s) { *s ^= *s << 13; *s ^= *s >> 7; *s ^= *s << 17; return *s; }
static void crowd(PlatThreadFn fn, int n, int until_stop) {
    PlatThread *t[16];
    plat_xchg32(&stop, 0);
    for (int i = 0; i < n; i++) t[i] = plat_thread_new(fn, (void *)(intptr_t)i, "crowd");
    if (until_stop) plat_sleep_ms((uint32_t)(secs * 1000));
    plat_xchg32(&stop, 1);
    for (int i = 0; i < n; i++) plat_thread_join(t[i]);
}

static char top[64];   // the folder all of this happens in
static const char *in_top(const char *name) {   // never freed: names are kept while others are made
    char *p = malloc(strlen(top) + strlen(name) + 2);
    return p ? strcat(strcat(strcpy(p, top), "/"), name) : top;
}
static int remove_one(const char *name, int kind, uint64_t size, void *dir) {
    char path[600];
    (void)size;
    snprintf(path, sizeof path, "%s/%s", (const char *)dir, name);
    if (kind == PLAT_FS_DIR) plat_fs_list(path, remove_one, path);
    if (plat_fs_unlink(path)) plat_fs_rmdir(path);
    return 1;
}
static void clear(const char *dir) {
    char path[300];
    snprintf(path, sizeof path, "%s", dir);
    plat_fs_list(path, remove_one, path);
    plat_fs_rmdir(path);
}

// ---- what each call promises, one after the other
typedef struct { int n; char all[2000]; } Names;
static int take(const char *name, void *ctx) {
    Names *l = ctx;
    l->n++;
    strcat(strcat(l->all, name), "|");
    return 1;
}
static int take_two(const char *name, void *ctx) { return take(name, ctx) && ((Names *)ctx)->n < 2; }
static int take_kind(const char *name, int kind, uint64_t size, void *ctx) {
    Names *l = ctx;
    char line[200];
    snprintf(line, sizeof line, "%s:%d:%llu|", name, kind, kind == PLAT_FS_FILE ? (unsigned long long)size : 0ull);
    strcat(l->all, line);
    return ++l->n < 100;
}
static int same(const char *path, const void *data, uint64_t n) {
    uint64_t size = 0;
    uint8_t *got = plat_file_read(path, &size);
    int ok = got && size == n && !memcmp(got, data, n) && !got[n];
    free(got);
    return ok;
}

static void test_rules(void) {
    static const char odd[] = "\xd0\x97\xd0\xb5\xd0\xbb\xd1\x8c\xd0\xb4\xd0\xb0 \xe3\x82\xbc\xe3\x83\xab\xe3\x83\x80 \xf0\x9f\x97\xa1.txt";   // three scripts
    const char *a = in_top("a.txt");
    char deep[300], full[1100];
    uint64_t size = 77;
    Names left = {0};
    snprintf(deep, sizeof deep, "%s/one/two/three", top);
    plat_file_mkdir_p(deep);
    plat_file_mkdir_p(deep);
    CHECK(plat_dir_exists(deep) && !plat_file_exists(deep) && plat_fs_kind(deep) == PLAT_FS_DIR && plat_fs_is_dir(deep), "folders not made");
    strcat(deep, "/four/");
    plat_file_mkdir_p(deep);
    CHECK(plat_dir_exists(deep), "a path that ends in a separator is not made");

    CHECK(!plat_file_exists(a) && plat_file_size(a) == -1 && plat_fs_kind(a) == PLAT_FS_MISSING && !plat_file_read(a, &size) && size == 77, "nothing is something");
    CHECK(!plat_file_open(a) && !plat_file_open_shared(a), "a missing file opens");
    CHECK(plat_file_write(a, "hello", 5) && same(a, "hello", 5) && plat_file_size(a) == 5 && plat_file_exists(a) && !plat_dir_exists(a), "not written");
    CHECK(plat_file_write(a, "", 0) && plat_file_size(a) == 0 && !plat_file_read(a, &size), "not emptied");
    CHECK(plat_file_write_atomic(a, "hallo", 5) && same(a, "hallo", 5), "not replaced");
    CHECK(plat_file_write_volatile(a, "hollow", 6) && same(a, "hollow", 6), "not replaced");
    CHECK(!plat_file_write_atomic(in_top("no/such/folder"), "x", 1) && !plat_file_write(in_top("no/such/folder"), "x", 1), "written nowhere");
    CHECK(!plat_file_write_atomic(in_top("one"), "x", 1) && plat_dir_exists(in_top("one")), "a folder was replaced by a file");
    CHECK(plat_file_list(top, ".tmp", take, &left) && !left.n, "a refused replacement left %s", left.all);
    CHECK(plat_file_truncate(a, 3) && same(a, "hol", 3) && plat_file_flush(a), "not cut");
    CHECK(!plat_file_truncate(in_top("none"), 3) && !plat_file_flush(in_top("none")) && !plat_file_exists(in_top("none")), "cut nothing");
    CHECK(plat_file_write(in_top(odd), odd, sizeof odd) && same(in_top(odd), odd, sizeof odd), "a name in other scripts");
    CHECK(plat_full_path(a, full, sizeof full) && plat_path_absolute(full) && same(full, "hol", 3) && !plat_full_path(a, full, 5), "full path %s", full);
    CHECK(plat_temp_dir(full, sizeof full) && plat_dir_exists(full) && full[strlen(full) - 1] != '/' && full[strlen(full) - 1] != '\\', "temp %s", full);

#ifndef _WIN32
    CHECK(!plat_file_read("/sys/kernel/mm/transparent_hugepage/enabled", &size), "a file shorter than its size says was read");
#endif

    // read-only: replacing and writing leave it, the save folders' delete does not
    CHECK(plat_file_set_readonly(a, 1), "not made read-only");
#ifndef _WIN32
    if (geteuid())
#endif
        CHECK(!plat_file_write(a, "x", 1) && !plat_file_write_atomic(a, "x", 1) && !plat_file_write_volatile(a, "x", 1) && same(a, "hol", 3), "a read-only file changed");
    CHECK(plat_file_set_readonly(a, 0) && plat_file_write_atomic(a, "x", 1) && same(a, "x", 1), "still read-only");
    CHECK(plat_file_set_readonly(a, 1) && plat_fs_unlink(a) == PLAT_FS_OK && !plat_file_exists(a), "a read-only file stays");
    CHECK(!plat_file_set_readonly(a, 1), "nothing made read-only");

    int err = 99;
    const char *b = in_top("b.bin");
    PlatFile *f = plat_fs_create(b, &err);
    CHECK(f && plat_file_pwrite(f, "0123456789", 10, 0) == 10 && plat_file_pwrite(f, "AB", 2, 4) == 2 && plat_file_fsync(f), "create");
    plat_file_close(f);
    CHECK(!plat_fs_create(b, &err) && err == PLAT_FS_EXISTS, "made twice: %d", err);
    CHECK(!plat_fs_create(in_top("no/file"), &err) && err == PLAT_FS_NOT_FOUND, "made nowhere: %d", err);
    CHECK(!plat_fs_open(in_top("none"), 0, &err) && err == PLAT_FS_NOT_FOUND, "opened nothing: %d", err);
    CHECK(!plat_fs_open(in_top("one"), 0, &err), "opened a folder");
    char got[32] = "";
    f = plat_fs_open(b, 1, &err);
    CHECK(f && plat_file_pread(f, got, 20, 2) == 8 && !memcmp(got, "23AB6789", 8), "read %s", got);
    CHECK(plat_file_pread(f, got, 20, 10) == 0 && plat_file_pread(f, got, 20, 1ull << 33) == 0, "read behind the end");
    CHECK(plat_file_set_size(f, 6) == PLAT_FS_OK && plat_file_pread(f, got, 20, 0) == 6, "size not set");
    PlatFileId id, id2;
    CHECK(plat_file_id(f, &id) && id.size == 6, "id");
    plat_file_close(f);
    plat_file_close(NULL);
    f = plat_file_open(b);
    void *closed = plat_mem_alloc(1 << 16);
    plat_mem_protect((uint64_t)(uintptr_t)closed, 1 << 16, PLAT_PROT_READ);
    CHECK(f && plat_file_id(f, &id2) && !memcmp(&id, &id2, sizeof id), "another id");
    CHECK(plat_file_pread(f, closed, 6, 0) == -2, "a read into a closed page");
    CHECK(plat_file_pread(f, got, 6, 0) == 6, "a read after a refused one");
    const char *view = plat_file_map(f);
    CHECK(view && !memcmp(view, "0123AB", 6), "not mapped");
    plat_file_close(f);

    // names
    const char *c = in_top("c.bin"), *d = in_top("d.bin");
    CHECK(plat_fs_link(b, c) == PLAT_FS_OK && plat_fs_links(b) == 2 && plat_fs_links(c) == 2 && plat_fs_links(d) == 0, "no hard link");
    CHECK(plat_fs_link(b, c) == PLAT_FS_EXISTS && plat_fs_link(d, in_top("e")) == PLAT_FS_NOT_FOUND, "a wrong hard link");
    CHECK(plat_fs_unlink(c) == PLAT_FS_OK && plat_fs_links(b) == 1 && plat_file_write(c, "c", 1), "a hard link stays");
    CHECK(plat_fs_rename(c, b, 0) == PLAT_FS_EXISTS && plat_file_exists(c) && plat_file_size(b) == 6, "a rename replaced");
    CHECK(plat_fs_rename(c, d, 1) == PLAT_FS_OK && plat_file_exists(d) && !plat_file_exists(c), "no rename");
    CHECK(plat_fs_rename(c, d, 0) == PLAT_FS_NOT_FOUND || plat_fs_rename(c, in_top("e"), 0) == PLAT_FS_NOT_FOUND, "a rename of nothing");
    CHECK(plat_file_write(in_top("e"), "e", 1) && plat_file_replace(in_top("e"), d) && same(d, "e", 1) && !plat_file_exists(in_top("e")), "not replaced");
    CHECK(!plat_file_replace(in_top("e"), d), "replaced by nothing");
    CHECK(plat_fs_mkdir(in_top("one")) == PLAT_FS_EXISTS && plat_fs_mkdir(in_top("x/y")) == PLAT_FS_NOT_FOUND, "mkdir");
    int code = plat_fs_os_error();
    errno = 0;
    CHECK(code && plat_fs_os_error() == code, "the error code of a failed call changes by itself");
    CHECK(plat_fs_rmdir(in_top("one")) == PLAT_FS_NOT_EMPTY && plat_fs_rmdir(in_top("none")) == PLAT_FS_NOT_FOUND, "rmdir");
    CHECK(plat_fs_unlink(in_top("none")) == PLAT_FS_NOT_FOUND, "unlink");
    plat_fs_sync_dir(top);
    int64_t t = 0;
    uint64_t room = 0, all = 0;
    CHECK(plat_fs_mtime(d, &t) && llabs(t - (int64_t)(plat_unix_time_ns() / 1000000000u)) < 100 && plat_fs_mtime(top, &t), "time %lld", (long long)t);
    CHECK(!plat_fs_mtime(in_top("none"), &t), "the time of nothing");
    CHECK(plat_fs_space(top, &room, &all) && room && room <= all && !plat_fs_space(in_top("none"), &room, &all), "room");

    // lists
    const char *l = in_top("list");
    char sub[300];
    plat_file_mkdir_p(in_top("list/sub.txt"));
    snprintf(sub, sizeof sub, "%s", in_top("list/"));
    static const char *const files[] = {"a.txt", "b.txt", "c.txtx", "d.tx", ".txt"};
    for (int i = 0; i < 5; i++) CHECK(plat_file_write(strcat(strcpy(full, sub), files[i]), files[i], (size_t)i + 1), "write");
    Names n = {0};
    CHECK(plat_file_list(l, ".txt", take, &n) && n.n == 2 && strstr(n.all, "a.txt|") && strstr(n.all, "b.txt|"), "listed %s", n.all);
#ifdef _WIN32
    n = (Names){0};
    CHECK(plat_file_list(l, ".TXT", take, &n) && n.n == 2, "another case: %s", n.all);
#endif
    n = (Names){0};
    CHECK(plat_file_list(l, "", take_two, &n) && n.n == 2, "went on: %s", n.all);
    CHECK(!plat_file_list(in_top("none"), "", take, &n), "listed nothing");
    n = (Names){0};
    CHECK(plat_fs_list(l, take_kind, &n) == PLAT_FS_OK && n.n == 6 && strstr(n.all, "sub.txt:1:0|") && strstr(n.all, "d.tx:0:4|"), "list %s", n.all);
    CHECK(plat_fs_list(in_top("none"), take_kind, &n) == PLAT_FS_NOT_FOUND && plat_fs_list(d, take_kind, &n) == PLAT_FS_NOT_FOUND, "a list of nothing");
}

// ---- links
static int make_link(const char *to, const char *path, int dir) {
#ifdef _WIN32
    wchar_t a[300], b[300];
    MultiByteToWideChar(CP_UTF8, 0, to, -1, a, 300);
    MultiByteToWideChar(CP_UTF8, 0, path, -1, b, 300);
    for (wchar_t *p = a; *p; p++) if (*p == L'/') *p = L'\\';
    return CreateSymbolicLinkW(b, a, 2 | (dir ? 1 : 0)) != 0;   // 2: without administrator rights in developer mode
#else
    (void)dir;
    return !symlink(to, path);
#endif
}
static void test_links(void) {
    plat_file_mkdir_p(in_top("real"));
    plat_file_write(in_top("real/f.txt"), "1234", 4);
    plat_file_write(in_top("g.txt"), "123456", 6);
    plat_file_mkdir_p(in_top("links"));
    if (!make_link("../real", in_top("links/dir.txt"), 1)) {
        printf("           (no right to make links here)\n");
        return;
    }
    make_link("../g.txt", in_top("links/file.txt"), 0);
    make_link("../nothing", in_top("links/broken.txt"), 0);
    const char *dir = in_top("links/dir.txt"), *file = in_top("links/file.txt"), *broken = in_top("links/broken.txt");
    CHECK(plat_fs_kind(dir) == PLAT_FS_LINK && plat_fs_kind(file) == PLAT_FS_LINK && plat_fs_kind(broken) == PLAT_FS_LINK, "not links");
    CHECK(plat_fs_is_dir(dir) && plat_dir_exists(dir) && !plat_fs_is_dir(file) && !plat_fs_is_dir(broken), "not followed");
    CHECK(plat_file_exists(file) && plat_file_size(file) == 6 && !plat_file_exists(broken) && plat_file_size(broken) == -1, "size %lld", (long long)plat_file_size(file));
    Names n = {0};
    CHECK(plat_fs_list(in_top("links"), take_kind, &n) == PLAT_FS_OK && n.n == 3 && strstr(n.all, "dir.txt:2:0") && strstr(n.all, "file.txt:2:0"), "list %s", n.all);
    n = (Names){0};
    CHECK(plat_file_list(in_top("links"), ".txt", take, &n) && n.n == 1 && !strcmp(n.all, "file.txt|"), "files %s", n.all);
    CHECK(plat_fs_rmdir(dir) == PLAT_FS_OK && plat_fs_unlink(in_top("links/file.txt")) == PLAT_FS_OK, "a link stays");
    CHECK(same(in_top("real/f.txt"), "1234", 4) && same(in_top("g.txt"), "123456", 6), "a link's target was removed");
}

// ---- one file replaced by many threads while others read it: always one whole version, and never none
static volatile int64_t replaced, read_whole, late_reads;
static void fill(uint8_t *v, size_t n, uint8_t seed) {
    for (size_t i = 0; i < n; i++) v[i] = (uint8_t)(seed + i / 7);
}
static void replace_main(void *arg) {
    int me = (int)(intptr_t)arg;
    uint64_t s = 11 + (uint64_t)me;
    static __thread uint8_t v[40000];
    const char *path = in_top("replaced.bin");
    while (!stop) {
        if (me < GROUP / 2) {
            uint8_t seed = (uint8_t)rnd(&s);
            size_t n = 1000 + (size_t)seed * 150;   // the length follows from the first byte
            fill(v, n, seed);
            CHECK((rnd(&s) % 16 ? plat_file_write_volatile : plat_file_write_atomic)(path, v, n), "not replaced");
            plat_inc64(&replaced);
            plat_wait_ns(200000);
        } else {
            uint64_t n = 0;
            uint8_t *got = plat_file_read(path, &n);
            if (!got) plat_inc64(&late_reads);
            else {
                CHECK(n == 1000 + (uint64_t)got[0] * 150, "%llu bytes of version %d", (unsigned long long)n, got[0]);
                fill(v, n <= sizeof v ? n : 0, got[0]);
                CHECK(!memcmp(v, got, n <= sizeof v ? n : 0), "two versions in one");
                plat_inc64(&read_whole);
            }
            free(got);
        }
        plat_inc64(&progress);
    }
}
static void test_replace(void) {
    uint8_t v[1000];
    fill(v, sizeof v, 0);
    plat_file_write(in_top("replaced.bin"), v, sizeof v);
    replaced = read_whole = late_reads = 0;
    crowd(replace_main, GROUP, 1);
    CHECK(replaced && read_whole, "%lld replaced, %lld read", (long long)replaced, (long long)read_whole);
#ifndef _WIN32
    CHECK(!late_reads, "%lld reads found no file", (long long)late_reads);
#else
    CHECK(late_reads * 20 < read_whole, "%lld reads of %lld found no file", (long long)late_reads, (long long)read_whole);   // Windows has such a moment
#endif
    Names n = {0};
    CHECK(plat_file_list(top, ".tmp", take, &n) && !n.n, "left behind: %s", n.all);
}

// ---- one handle, many threads, each at its own offsets
static PlatFile *shared;
static void offsets_main(void *arg) {
    uint64_t me = (uint64_t)(intptr_t)arg, s = 21 + me;
    static __thread uint64_t v[1024], w[1024];
    while (!stop) {
        uint64_t part = me * (1 << 20) + rnd(&s) % 100 * 8192, tag = rnd(&s);
        uint32_t n = 8 * (uint32_t)(1 + rnd(&s) % 1024);
        for (uint32_t i = 0; i < n / 8; i++) v[i] = tag + i;
        CHECK(plat_file_pwrite(shared, v, n, part) == n, "write");
        CHECK(plat_file_pread(shared, w, n, part) == n && !memcmp(v, w, n), "another thread's bytes at %llu", (unsigned long long)part);
        plat_inc64(&progress);
    }
}
static void test_offsets(void) {
    int err;
    plat_file_write(in_top("offsets.bin"), "", 0);
    shared = plat_fs_open(in_top("offsets.bin"), 1, &err);
    CHECK(shared && plat_file_set_size(shared, GROUP << 20) == PLAT_FS_OK, "no file");
    if (shared) crowd(offsets_main, GROUP, 1);
    plat_file_close(shared);
}

// ---- appending
static PlatAppend *appended;
static volatile int64_t lines;
static void append_main(void *arg) {
    char line[200];
    for (int k = 0; !stop; k++) {
        int len = 20 + (k * 7 + (int)(intptr_t)arg) % 150;
        memset(line, 'a' + (int)(intptr_t)arg, sizeof line);
        line[len] = '\n';
        CHECK(plat_append_write(appended, line, (size_t)len + 1), "not appended");
        plat_inc64(&lines);
        plat_inc64(&progress);
        if (k % 64 == 0) plat_wait_ns(100000);
    }
}
static void test_append(void) {
    const char *path = in_top("log.txt");
    plat_file_write(path, "old\n", 4);
    lines = 0;
    appended = plat_append_open(path);
    CHECK(appended != NULL && plat_file_size(path) == 0, "not opened empty");
    if (!appended) return;
    crowd(append_main, GROUP, 1);
    PlatFile *f = plat_file_open_shared(path);
    CHECK(f != NULL, "not readable while it is open");
    plat_file_close(f);
    uint64_t n = 0;
    int64_t seen = 0;
    uint8_t *v = plat_file_read(path, &n);
    CHECK(v != NULL, "not read");
    for (uint64_t i = 0, from = 0; v && i < n; i++) {
        if (v[i] != '\n') {
            CHECK(v[i] == v[from], "two lines in one");
            continue;
        }
        CHECK(i - from >= 20, "a cut line");
        from = i + 1;
        seen++;
    }
    free(v);
    CHECK(seen == lines, "%lld of %lld lines", (long long)seen, (long long)lines);
}

// ---- a folder listed while files come and go: what stays is there every time, once, with the identity it has when open
enum { STAY = 300 };
static PlatFileId stays[STAY];
typedef struct { uint8_t seen[STAY]; int with_id; } Seen;
static int seen_id(const char *name, int kind, const PlatFileId *id, void *ctx) {
    Seen *l = ctx;
    int i;
    CHECK(kind == PLAT_FS_FILE, "%s is of kind %d", name, kind);
    if (sscanf(name, "stay%d", &i) == 1) {
        l->seen[i]++;
        if (id) CHECK(!memcmp(id, &stays[i], sizeof *id), "%s has another identity", name);
        l->with_id += id != NULL;
    }
    return 1;
}
static int seen_size(const char *name, int kind, uint64_t size, void *ctx) {
    int i;
    (void)kind;
    if (sscanf(name, "stay%d", &i) == 1) {
        ((Seen *)ctx)->seen[i]++;
        CHECK(size == (uint64_t)i, "%s has %llu bytes", name, (unsigned long long)size);
    }
    return 1;
}
static void list_main(void *arg) {
    int me = (int)(intptr_t)arg;
    char path[300];
    for (int k = 0; !stop; k++) {
        if (me < 3) {
            snprintf(path, sizeof path, "%s/many/tmp%d-%d", top, me, k % 50);   // behind the others: the first ones vouch for the list
            if (k % 100 < 50) plat_file_write(path, "x", 1);
            else plat_file_delete(path);
        } else {
            Seen l = {0};
            snprintf(path, sizeof path, "%s/many", top);
            int e = k % 2 ? plat_fs_list(path, seen_size, &l) : plat_fs_list_ids(path, seen_id, &l);
            CHECK(e == PLAT_FS_OK, "the list ended with %d (%d)", e, plat_fs_os_error());
            for (int i = 0; i < STAY; i++) CHECK(l.seen[i] == 1, "stay%d is there %d times", i, l.seen[i]);
            if (k % 2 == 0) CHECK(l.with_id >= STAY - 4, "%d identities", l.with_id);
        }
        plat_inc64(&progress);
    }
}
static void test_list(void) {
    char path[300], v[STAY] = {0};
    plat_file_mkdir_p(in_top("many"));
    for (int i = 0; i < STAY; i++) {
        snprintf(path, sizeof path, "%s/many/stay%d", top, i);
        plat_file_write(path, v, (size_t)i);
        PlatFile *f = plat_file_open(path);
        CHECK(f && plat_file_id(f, &stays[i]), "no file");
        plat_file_close(f);
    }
    crowd(list_main, GROUP, 1);
}

// ---- races for one name: one thread wins, and the others learn why they did not
static volatile int32_t round_no, won[4], finished;
static void race_main(void *arg) {
    int me = (int)(intptr_t)arg;
    char own[300], name[4][300];
    snprintf(own, sizeof own, "%s/racer%d", top, me);
    for (int r = 1; r <= 60; r++) {
        for (int k = 0; k < 4; k++) snprintf(name[k], sizeof name[k], "%s/prize%d-%d", top, r, k);
        plat_file_write(own, "r", 1);
        plat_inc32(&finished);
        while (plat_add32(&round_no, 0) < r) plat_yield();
        int err = 0, e;
        PlatFile *f = plat_fs_create(name[0], &err);
        if (f) plat_inc32(&won[0]);
        else CHECK(err == PLAT_FS_EXISTS || err == PLAT_FS_BUSY, "create: %d", err);
        plat_file_close(f);
        if (!(e = plat_fs_mkdir(name[1]))) plat_inc32(&won[1]);
        else CHECK(e == PLAT_FS_EXISTS, "mkdir: %d", e);
        if (!(e = plat_fs_link(own, name[2]))) plat_inc32(&won[2]);
        else CHECK(e == PLAT_FS_EXISTS, "link: %d", e);
        if (!(e = plat_fs_rename(own, name[3], 0))) plat_inc32(&won[3]);
        else CHECK(e == PLAT_FS_EXISTS, "rename: %d (%d)", e, plat_fs_os_error());
        plat_inc64(&progress);
    }
    plat_inc32(&finished);
}
static void race_judge(void *arg) {
    (void)arg;
    for (int r = 1; r <= 61; r++) {
        while (plat_add32(&finished, 0) < GROUP) plat_yield();
        for (int k = 0; r > 1 && k < 4; k++) {
            CHECK(won[k] == 1, "race %d has %d winners", k, won[k]);
            plat_xchg32(&won[k], 0);
        }
        plat_xchg32(&finished, 0);
        plat_xchg32(&round_no, r);
    }
}
static void test_race(void) {
    round_no = finished = 0;
    PlatThread *judge = plat_thread_new(race_judge, NULL, "judge");
    crowd(race_main, GROUP, 0);
    plat_thread_join(judge);
}

// ---- the profile lock, between processes: this program again as "holder <folder>"
static int holder(const char *dir) {
    int busy;
    PlatProfileLock *l = plat_profile_lock(dir, &busy);
    puts(l ? "holds it" : busy ? "busy" : "error");
    fflush(stdout);
    if (l) getchar();   // until the pipe closes
    plat_exit(0);
}
static FILE *start_holder(const char *dir, const char *mode) {
    char cmd[1200];
#ifdef _WIN32
    snprintf(cmd, sizeof cmd, "\"\"%s\" holder %s\"", self_path, dir);
    return _popen(cmd, mode);
#else
    snprintf(cmd, sizeof cmd, "exec '%s' holder %s", self_path, dir);
    return popen(cmd, mode);
#endif
}
static int ask_holder(const char *dir, const char *expected) {
    char line[100] = "";
    FILE *f = start_holder(dir, "r");
    if (f && !fgets(line, sizeof line, f)) line[0] = 0;
    if (f) pclose(f);
    if (strncmp(line, expected, strlen(expected))) printf("a second process says %s", line);
    return !strncmp(line, expected, strlen(expected));
}
static void test_lock(void) {
    int busy = 5;
    const char *dir = in_top("profile/of/me");
    CHECK(!plat_profile_lock("", &busy) && !busy && !plat_profile_lock(NULL, &busy), "a lock on nothing");
    FILE *other = start_holder(dir, "w");
    PlatProfileLock *mine = NULL;
    int tries = 0;
    for (; tries < 200; tries++) {   // until the other process has it
        mine = plat_profile_lock(dir, &busy);
        if (!mine) break;
        plat_file_close((PlatFile *)mine);
        plat_sleep_ms(20);
        plat_inc64(&progress);
    }
    CHECK(!mine && busy == 1, "two processes hold the lock (busy %d)", busy);
    char path[300];
    snprintf(path, sizeof path, "%s/.totk.lock", dir);
    uint64_t n;
    PlatFile *f = plat_file_open_shared(path);
    CHECK(f && plat_file_pread(f, &n, 8, 0) == 0, "the lock's file cannot be read");
    plat_file_close(f);
    if (other) pclose(other);   // it ends without a word
    mine = plat_profile_lock(dir, &busy);
    CHECK(mine && !busy, "the lock outlives its process");
    CHECK(!plat_profile_lock(dir, &busy) && busy == 1, "taken twice by one process");
    CHECK(ask_holder(dir, "busy"), "a second process gets the lock");
#ifdef _WIN32
    CHECK(plat_fs_unlink(path) != PLAT_FS_OK, "the held file was deleted");
#endif
}

// ---- who holds a folder
static void test_busy(void) {
    char why[300] = "x";
    plat_file_mkdir_p(in_top("held/deep"));
    plat_file_write(in_top("held/deep/f"), "x", 1);
    plat_fs_busy_reason(in_top("held"), why, sizeof why);
    CHECK(!*why, "nobody: %s", why);
#ifdef _WIN32
    char me[20];
    PlatFile *f = plat_file_open(in_top("held/deep/f"));
    CHECK(plat_fs_rename(in_top("held"), in_top("held2"), 0) == PLAT_FS_BUSY, "renamed over an open file");
    plat_fs_busy_reason(in_top("held"), why, sizeof why);
    snprintf(me, sizeof me, " %u", plat_process_id());
    CHECK(strstr(why, me), "holder %s is not in \"%s\"", me, why);
    plat_file_close(f);
#endif
    CHECK(plat_fs_rename(in_top("held"), in_top("held2"), 1) == PLAT_FS_OK && plat_file_exists(in_top("held2/deep/f")), "not renamed");
}

#ifdef _WIN32
// ---- a file that another program holds for a moment, as a virus scanner does
static HANDLE held;
static uint64_t let_go_at;
static void let_go_main(void *arg) { (void)arg; plat_sleep_ms(8); CloseHandle(held); let_go_at = plat_now_ns(); }
static void test_moment(void) {
    const char *path = in_top("moment.txt");
    wchar_t w[300];
    MultiByteToWideChar(CP_UTF8, 0, path, -1, w, 300);
    int saved = 0;
    for (int i = 0; i < 100 && saved < 5; i++) {
        plat_file_write(path, "old", 3);
        uint64_t t0 = plat_now_ns();
        held = CreateFileW(w, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        PlatThread *t = plat_thread_new(let_go_main, NULL, "moment");
        int ok = plat_file_write_atomic(path, "new", 3);
        plat_thread_join(t);
        // on a starved machine the holder lets go too late to count
        CHECK(ok || let_go_at - t0 > 25000000, "not saved because of a moment of %u us", (unsigned)((let_go_at - t0) / 1000));
        CHECK(same(path, ok ? "new" : "old", 3), "neither the old nor the new contents");
        saved += ok;
    }
    CHECK(saved == 5, "saved only %d times beside a holder that lets go", saved);
    held = CreateFileW(w, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    CHECK(!plat_file_write_atomic(path, "never", 5) && same(path, "new", 3), "replaced a held file");
    CloseHandle(held);
    Names left = {0};
    CHECK(plat_file_list(top, ".tmp", take, &left) && !left.n, "a refused replacement left %s", left.all);
}
#endif

int main(int argc, char **argv) {
    static const struct { const char *name; void (*fn)(void); } tests[] = {
        {"rules", test_rules}, {"links", test_links}, {"replace", test_replace}, {"offsets", test_offsets}, {"append", test_append},
        {"list", test_list}, {"race", test_race}, {"lock", test_lock}, {"busy", test_busy},
#ifdef _WIN32
        {"moment", test_moment},
#endif
    };
    self_path = argv[0];
    if (argc == 3 && !strcmp(argv[1], "holder")) return holder(argv[2]);
    if (argc > 1) secs = atof(argv[1]);
    snprintf(top, sizeof top, "files-%u", plat_process_id());
    plat_file_mkdir_p(top);
    plat_thread_spawn(watchdog, NULL, "watchdog", 0);
    for (size_t i = 0; i < sizeof tests / sizeof *tests; i++) {
        if (argc > 2 && strcmp(argv[2], tests[i].name)) continue;
        now_running = tests[i].name;
        int before = failures;
        uint64_t t0 = plat_now_ns();
        tests[i].fn();
        printf("%-10s %s  %.2f s\n", tests[i].name, failures == before ? "ok" : "FAILED", (double)(plat_now_ns() - t0) / 1e9);
        fflush(stdout);
    }
    printf("           (%lld replaced, %lld read, %lld reads came too early)\n", (long long)replaced, (long long)read_whole, (long long)late_reads);
    clear(top);
    return failures ? 1 : 0;
}
