// The save while the game runs (runtime/save_live.c, built into this file): threads that change the save while it is
// committed, what the rest of the port is told about it, the version a backup names. Every save is made up here.
#include "platform/platform.h"
#define T_HOST
#include "files_test.h"
#include "fs.h"

int cfg_int(const char *name) { return (void)name, 3; }
static volatile int32_t version = 143;
#define rt_game_version (*(const volatile int32_t *)&version)
#include "dirtree.h"
#include "save_store.h"
static volatile int32_t slow_settle, no_thread, spawns;
static int t_settle(SaveStore *s) {   // the second half of a commit, made to take longer
    for (int i = 0; i < 400 && plat_cas32(&slow_settle, 0, 0); i++) plat_sleep_ms(5);
    return save_store_settle(s);
}
static int t_spawn(PlatThreadFn f, void *a, const char *n, size_t s) { return plat_inc32(&spawns), !no_thread && plat_thread_spawn(f, a, n, s); }
#define save_store_settle t_settle
#define plat_thread_spawn t_spawn
#include "save_live.c"
#undef save_store_settle
#undef plat_thread_spawn

#define USER "00000000000000020000000000000001"
static char top[1000];
static const char *work;
static char *in(const char *folder, const char *name) {
    static __thread char p[4][1300];
    static __thread int k;
    snprintf(p[k = (k + 1) % 4], sizeof *p, "%s/%s", folder, name);
    return p[k];
}
static int number_in(const char *folder, const char *name) {
    uint64_t n = 0;
    char *t = (char *)plat_file_read(in(folder, name), &n);
    int v = t && n == 200 ? atoi(t) : -1;
    for (uint64_t i = 100; v >= 0 && i < n; i++) if (t[i] != 'a' + v % 26) v = -2;
    free(t);
    return v;
}
static void put(const char *name, int v) {
    char t[200] = {0}, *p = in(work, name), *end = strrchr(p, '/');
    snprintf(t, sizeof t, "%d", v), memset(t + 100, 'a' + v % 26, 100);
    *end = 0, tree_make(p), *end = '/';
    CHECK(plat_file_write(p, t, sizeof t), "write %s", p);
}
static void change(const char *name, int v) {   // as nn::fs does it: a guard around the write
    SaveChange c SAVE_CHANGE = {0};
    save_live_change(&c), save_live_change(&c);
    put(name, v);
}
static int committed(const char *name) { return number_in(save_live_committed(), name); }

static void slow_change(void *a) {
    SaveChange c SAVE_CHANGE = {0};
    save_live_change(&c);
    put("pair/a", 1), plat_xchg32(a, 1), plat_sleep_ms(150), put("pair/b", 1);
}
static void go_on(void *a) { (void)a, plat_sleep_ms(150), plat_xchg32(&slow_settle, 0); }

// ---- threads: each change writes two files with one number, a commit must never hold one without the other
enum { WRITERS = 5 };
static volatile int32_t end;
static int32_t changed[WRITERS];
static void writer(void *arg) {
    int me = (int)(intptr_t)arg;
    char a[60], b[60];
    snprintf(a, sizeof a, "t_%02d/progress.sav", me), snprintf(b, sizeof b, "t_%02d/caption.sav", me);
    for (int v = 1; !plat_cas32(&end, 0, 0); v++) {
        SaveChange c SAVE_CHANGE = {0};
        save_live_change(&c);
        put(a, v);
        if (v % 7 == 0) plat_sleep_ms(1);
        put(b, v);
        changed[me] = v;
    }
}
static void threads(void) {
    PlatThread *t[WRITERS];
    for (int i = 0; i < WRITERS; i++) t[i] = plat_thread_new(writer, (void *)(intptr_t)i, "writer");
    int seen[WRITERS] = {0}, commits_seen = 0;
    uint64_t from = plat_now_ms();
    while (plat_now_ms() - from < 6000 || (commits_seen < 6 && plat_now_ms() - from < 60000)) {   // a busy PC gets longer
        save_live_commit();
        if (commits_seen % 3 == 0) save_live_commit();   // one right after another
        fs_save_flush();
        commits_seen++;
        for (int i = 0; i < WRITERS; i++) {
            char a[60], b[60];
            snprintf(a, sizeof a, "t_%02d/progress.sav", i), snprintf(b, sizeof b, "t_%02d/caption.sav", i);
            int x = committed(a), y = committed(b);
            CHECK(x == y && (x >= seen[i] || (x == -1 && !seen[i])), "commit %d, thread %d: %d and %d after %d", commits_seen, i, x, y, seen[i]);
            seen[i] = x < 0 ? 0 : x;
        }
    }
    plat_xchg32(&end, 1);
    for (int i = 0; i < WRITERS; i++) plat_thread_join(t[i]);
    save_live_commit(), fs_save_flush();
    int all = 0;
    for (int i = 0; i < WRITERS; i++) {
        char a[60];
        snprintf(a, sizeof a, "t_%02d/progress.sav", i);
        CHECK(committed(a) == changed[i], "thread %d: its last change %d is not in the last commit, %d is", i, changed[i], committed(a));
        all += changed[i];
    }
    CHECK(commits_seen > 5 && all > 200, "%d commits, %d changes", commits_seen, all);
    printf("%d changes on %d threads during %d commits\n", all, WRITERS, commits_seen);
}

int main(void) {
    CHECK(plat_exe_path(top, sizeof top), "the test's folder");
    char *e = plat_last_sep(top), slot[64], q[1200], other[4];
    strcpy(e ? e + 1 : top, "save_live");
    CHECK(fs_save_copy_slot("slot_00", in(top, "early")) == -1 && !fs_save_busy() && !fs_save_commits(slot, sizeof slot) && !*slot, "before any storage");
    fs_save_flush();
    save_live_open(top, USER);
    work = save_live_mount();
    CHECK(plat_fs_is_dir(work) && !fs_save_busy() && !fs_save_commit_count() && !fs_save_load_count(), "a new save");
    save_live_commit();
    CHECK(!fs_save_commit_count() && strstr(t_log, "nothing changed"), "nothing to commit");
    *t_log = 0, save_live_commit();
    CHECK(!*t_log && !spawns, "told once");

    change("slot_02/progress.sav", 1);
    CHECK(fs_save_busy() && committed("slot_02/progress.sav") == -1, "a change is not in the save yet");
    save_live_commit(), fs_save_flush();
    CHECK(!fs_save_busy() && committed("slot_02/progress.sav") == 1 && fs_save_commit_count() == 1 && fs_save_commits(slot, sizeof slot) == 1 && !strcmp(slot, "slot_02"), "a commit: %s", slot);
    CHECK(fs_save_commits(other, sizeof other) == 1 && !strcmp(other, "slo"), "a small buffer");
    change("slot_02/progress.sav", 1), save_live_commit(), fs_save_flush();
    CHECK(fs_save_commit_count() == 2 && fs_save_commits(slot, sizeof slot) == 1, "the same bytes: a commit, no new save");

    // a commit returns at once; the game goes on as soon as the copy is made, a change after it is not in it
    slow_settle = 1;
    change("slot_01/progress.sav", 5), save_live_commit();
    CHECK(fs_save_busy(), "busy until it is done");
    change("slot_01/progress.sav", 6);
    CHECK(committed("slot_01/progress.sav") == -1 && fs_save_commits(slot, sizeof slot) == 2 && !strcmp(slot, "slot_01"), "the change did not wait for the rest of the commit");
    CHECK(fs_save_busy(), "still busy");
    slow_settle = 0, fs_save_flush();
    CHECK(committed("slot_01/progress.sav") == 5 && number_in(work, "slot_01/progress.sav") == 6 && fs_save_busy(), "the later change is still open");
    save_live_commit(), fs_save_flush();
    CHECK(committed("slot_01/progress.sav") == 6, "and in the next one");

    // one commit after the other, and none in the middle of a change
    PlatThread *t;
    slow_settle = 1, change("slot_01/progress.sav", 20), save_live_commit();
    while (live.copying) plat_sleep_ms(1);
    live.changed_at = 0;
    CHECK(!live.unsaved && fs_save_busy(), "busy while a commit is put in its place");
    change("slot_01/progress.sav", 6), t = plat_thread_new(go_on, NULL, "go on");
    save_live_commit();
    CHECK(committed("slot_01/progress.sav") != 5 && plat_cas32(&slow_settle, 0, 0) == 0, "a second commit waits for the first");
    fs_save_flush(), plat_thread_join(t);
    CHECK(committed("slot_01/progress.sav") == 6, "and is done after it");
    static volatile int32_t begun;
    t = plat_thread_new(slow_change, (void *)&begun, "slow change");
    while (!plat_cas32(&begun, 0, 0)) plat_sleep_ms(1);
    save_live_commit(), fs_save_flush(), plat_thread_join(t);
    CHECK(committed("pair/a") == 1 && committed("pair/b") == 1, "a change is in a commit as a whole: %d %d", committed("pair/a"), committed("pair/b"));

    // busy: a file open for writing, or a change of the last 3 s
    save_live_writing(1);
    CHECK(fs_save_busy(), "a file is open");
    save_live_writing(-1);
    CHECK(!fs_save_busy(), "closed");
    change("slot_01/progress.sav", 7), live.changed_at -= 2900000000u;
    CHECK(fs_save_busy(), "2.9 s after a change");
    live.changed_at -= 200000000u;
    CHECK(!fs_save_busy(), "3.1 s after it");
    save_live_read(), save_live_read();
    CHECK(fs_save_load_count() == 2, "loads");

    // mounts: the working copy lives as long as one is open, changes without a commit go with it
    CHECK(!strcmp(save_live_mount(), work) && number_in(work, "slot_01/progress.sav") == 7, "a second mount sees the same");
    save_live_unmount();
    CHECK(number_in(work, "slot_01/progress.sav") == 7, "the first is still open");
    change("slot_01/progress.sav", 7), save_live_unmount();
    CHECK(!tree_exists(work) && committed("slot_01/progress.sav") == 6 && strstr(t_log, "dropped") && !fs_save_busy(), "the last one is gone");
    save_live_mount();
    CHECK(number_in(work, "slot_01/progress.sav") == 6, "the save again");
    slow_settle = 1, change("slot_01/progress.sav", 8), save_live_commit(), slow_settle = 0;
    save_live_unmount();
    CHECK(committed("slot_01/progress.sav") == 8 && !tree_exists(work), "a commit right before the unmount is kept");
    save_live_mount();

    // a commit that fails: the changes stay open for the next one
    plat_file_write(in(top, "save-tx/staging"), "x", 1);
    char *block = tree_join(top, "save-tx/work/slot_01/progress.sav");
#ifdef _WIN32
    FILE *f;
    change("slot_01/progress.sav", 9);
    f = _fsopen(block, "r+b", 0x10);   // no other program may read it
    save_live_commit(), fs_save_flush();
    CHECK(f && committed("slot_01/progress.sav") == 8 && fs_save_busy(), "a working copy that cannot be read is not saved");
    if (f) fclose(f);
    save_live_commit(), fs_save_flush();
    CHECK(committed("slot_01/progress.sav") == 9 && !fs_save_busy(), "but by the next commit");
#endif
    free(block);
    no_thread = 1, change("slot_01/progress.sav", 10), save_live_commit();
    CHECK(committed("slot_01/progress.sav") == 10 && !fs_save_busy(), "without a thread the caller does it");
    no_thread = 0;

    snprintf(q, sizeof q, "%s/quick", top);
    CHECK(!fs_save_copy_slot("slot_01", q) && number_in(q, "progress.sav") == 10 && fs_save_copy_slot("slot_09", q) == -1 && !fs_save_recover_slot(q), "the quick save's copy");
    change("slot_01/progress.sav", 11), save_live_commit();
    CHECK(!fs_save_copy_slot("slot_01", q) && number_in(q, "progress.sav") == 11, "waits for the commit before it");

    threads();

    // the version in the backups is the game's
    for (int i = 0; i < 2; i++) {
        version = i ? 100 : 110;
        char t[1000], *user = i ? "00000000000000020000000000000003" : "00000000000000020000000000000002", said[60];
        snprintf(t, sizeof t, "%s%d", top, version);
        save_live_unmount(), save_store_close(&store), save_live_open(t, user), work = save_live_mount();
        change("slot_00/progress.sav", 1), save_live_commit(), change("slot_00/progress.sav", 2), save_live_commit(), fs_save_flush();
        TreeList l;
        tree_list(in(t, "save-backup"), &l);
        int found = 0;
        snprintf(said, sizeof said, "\"game_version\": \"%s\"", i ? "unknown" : "1.1.0");
        for (int k = 0; k < l.count; k++) {
            char m[1400];
            uint64_t n;
            snprintf(m, sizeof m, "%s/save-backup/%s/manifest.json", t, l.entry[k].name);
            char *text = (char *)plat_file_read(m, &n);
            found += text && strstr(text, said);
            free(text);
        }
        CHECK(found == l.count && found, "%d of %d backups say %s", found, l.count, said);
        tree_list_free(&l);
    }
    return t_result("the save while the game runs");
}
