// The production save commits (runtime/fs_host.c) on a private made-up profile, with files held open the way other
// programs hold them, and with the process ended at any change on the disk. One process is one run of the game.
#define _GNU_SOURCE
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include "platform/win32.c"
#else
#include "platform/linux.c"
#endif

// Every call that changes a name on the disk: before or after its n-th one the process ends (kill_at 2n or 2n + 1).
static int kill_at, changes;
static int step(void) {
    if (++changes == kill_at) _Exit(5);
    return 0;
}
static int counted(int result) { return step(), result; }
#define plat_fs_rename(a, b, durable) (step(), counted(plat_fs_rename(a, b, durable)))
#define plat_fs_unlink(a) (step(), counted(plat_fs_unlink(a)))
#define plat_fs_rmdir(a) (step(), counted(plat_fs_rmdir(a)))
#define plat_fs_mkdir(a) (step(), counted(plat_fs_mkdir(a)))
#define plat_fs_link(a, b) (step(), counted(plat_fs_link(a, b)))
#include "save_startup.c"

void rt_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt), printf("  "), vprintf(fmt, ap), puts(""), va_end(ap);
}
void rt_fatal(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt), printf("FATAL "), vprintf(fmt, ap), puts(""), va_end(ap), exit(76);
}
const RtConfig *rt_config(void) { abort(); }
const int rt_game_version = 121;
int cfg_int(const char *name) { return (void)name, 3; }   // the backups to keep
const char *cfg_get(const char *name) { return (void)name, "3"; }
void account_uid(uint64_t uid[2]) { uid[0] = 1; uid[1] = 2; }

static void game_saves(int n) {   // the two files of slot_00 are written, the one of slot_01 only at the first save
    static const char *const file[] = {"slot_00/a", "slot_00/b", "slot_01/keep"};
    for (int i = 0; i < (n == 1 ? 3 : 2); i++) {
        char *p = join(work_root, file[i]), *dir = strdup(p);
        *strrchr(dir, '/') = 0, make_dirs(dir);
        assert(plat_file_write(p, &n, sizeof n));
        free(p), free(dir);
    }
    save_dirty = 1;
    assert(!save_commit_locked());
}

// A program that reads the file and lets nobody rename or delete it meanwhile.
typedef struct { void *h; } Held;
static Held hold(const char *root) {
    char *p = join(root, "slot_01/keep");
#ifdef _WIN32
    Held held = {CreateFileA(p, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL)};
    assert(held.h != INVALID_HANDLE_VALUE);
#else
    Held held = {fopen(p, "rb")};   // holds nothing back on Linux
    assert(held.h);
#endif
    free(p);
    return held;
}
static void let_go(Held h) {
#ifdef _WIN32
    CloseHandle(h.h);
#else
    fclose(h.h);
#endif
}

static int number(const char *name) {   // what the game loads
    char *p = join(work_root, name);
    uint64_t n = 0;
    int *v = (int *)plat_file_read(p, &n), got = v && n == sizeof *v ? *v : -1;
    return free(p), free(v), got;
}

// <profile> load                    prints "loaded a b keep"
// <profile> <none|save|commit> [k]  saves 1 to 4: another program holds a file of the committed save during 2 and 3 (save),
//                                   one of the waiting commit from 3 on (commit), or none at all (none). k: ends at that
//                                   change of the disk, in save 4 or with load in the start
int main(int argc, char **argv) {
    assert(argc >= 3);
    int k = argc > 3 ? atoi(argv[3]) : 0, load = !strcmp(argv[2], "load");
    fs_host_set_profile(argv[1]);
    if (load) kill_at = k, changes = 0;
    storage_init(NULL);
    work_create();
    if (load) {
        kill_at = 0;
        printf("loaded %d %d %d\n", number("slot_00/a"), number("slot_00/b"), number("slot_01/keep"));
        return 0;
    }
    int save = !strcmp(argv[2], "save"), commit = !strcmp(argv[2], "commit");
    game_saves(1);
    Held h = {0};
    if (save || commit) h = hold(save_root);
    game_saves(2);
    if (commit) {
        Held waiting = hold(newest_save());
        let_go(h), h = waiting;
    }
    game_saves(3);
    if (save) let_go(h);   // else it is held to the end of this run
    kill_at = k, changes = 0;
    game_saves(4);
    printf("changes %d\n", changes);
    return 0;
}
