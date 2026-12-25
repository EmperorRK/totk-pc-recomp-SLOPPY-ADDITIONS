// The save on the disk (runtime/dirtree.c, save_backup.c and save_store.c, built into this file): the process is ended
// for real before and in the middle of every change a commit or a start makes to the disk, at any moment from outside,
// and changes are made to fail. After each, the next start has to find one whole save, the one before or the new one.
// Every save is made up here, in a folder of the test's own.
#include "platform/platform.h"
#define T_HOST
#include "files_test.h"
#ifdef _WIN32
#include <process.h>
#include <windows.h>
#else
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char **environ;
#endif

enum { KILLED = 77 };
static int changes, end_at = -1, fail_from = -1, fail_to, fail_code, other_volume;
static const char *refuse;   // a file under a path that holds this is open in another program

static void end_here(void) {   // as a crash or the task manager does: no handler runs, nothing is closed or flushed
#ifdef _WIN32
    TerminateProcess(GetCurrentProcess(), KILLED);
#else
    kill(getpid(), SIGKILL);
#endif
    for (;;) {}
}
static int hit(const char *path) {   // before every change to the disk: its error, 0 to go on
    int k = changes++;
    if (k == end_at) end_here();
    if (k >= fail_from && k < fail_to) return fail_code;
    return refuse && path && strstr(path, refuse) ? PLAT_FS_BUSY : 0;
}
static int is_save(const char *p) { return other_volume && strstr(p, "/save/"); }
static int t_mkdir(const char *p) { int e = hit(NULL); return e ? e : plat_fs_mkdir(p); }
static int t_rmdir(const char *p) { int e = hit(p); return e ? e : plat_fs_rmdir(p); }
static int t_unlink(const char *p) { int e = hit(p); return e ? e : plat_fs_unlink(p); }
static int t_link(const char *a, const char *b) { int e = hit(NULL); return e ? e : is_save(a) != is_save(b) ? PLAT_FS_XDEV : plat_fs_link(a, b); }
static int t_rename(const char *a, const char *b, int d) { int e = hit(a); return e ? e : is_save(a) != is_save(b) ? PLAT_FS_XDEV : plat_fs_rename(a, b, d); }
static PlatFile *t_create(const char *p, int *err) { int e = hit(NULL); return e ? *err = e, NULL : plat_fs_create(p, err); }
static int64_t t_pwrite(PlatFile *f, const void *b, uint32_t n, uint64_t at) {
    if (changes == end_at) plat_file_pwrite(f, b, n / 2, at);   // half of it lands
    return hit(NULL) ? plat_file_pwrite(f, b, n / 3, at) : plat_file_pwrite(f, b, n, at);
}
static int t_fsync(PlatFile *f) { return !hit(NULL) && plat_file_fsync(f); }
static int t_write(const char *p, const void *b, size_t n) {
    if (changes == end_at) plat_file_write(p, b, n / 2);
    return !hit(NULL) && plat_file_write(p, b, n);
}
static int t_list_fail;
static int t_list(const char *p, int (*cb)(const char *, int, uint64_t, void *), void *c) {
    return t_list_fail ? PLAT_FS_ERROR : plat_fs_list(p, cb, c);
}
static void t_sleep(uint32_t ms) {   // before a change is tried again
    changes--;   // so that a change keeps its number when another program held a file for a moment
    if (!refuse && fail_from < 0) plat_sleep_ms(ms);
}
static void t_reason(const char *p, char *out, size_t cap) { (void)p, (void)cap, *out = 0; }
int cfg_int(const char *name) { return (void)name, 3; }
const int rt_game_version = 143;
#define plat_fs_mkdir t_mkdir
#define plat_fs_rmdir t_rmdir
#define plat_fs_unlink t_unlink
#define plat_fs_link t_link
#define plat_fs_rename t_rename
#define plat_fs_create t_create
#define plat_file_pwrite t_pwrite
#define plat_file_fsync t_fsync
#define plat_file_write t_write
#define plat_fs_list t_list
#define plat_sleep_ms t_sleep
#define plat_fs_busy_reason t_reason
#include "dirtree.c"
#include "save_backup.c"
#define WAIT_MS STORE_WAIT_MS
#include "save_store.c"
#undef plat_fs_mkdir
#undef plat_fs_rmdir
#undef plat_fs_unlink
#undef plat_fs_link
#undef plat_fs_rename
#undef plat_fs_create
#undef plat_file_pwrite
#undef plat_file_fsync
#undef plat_file_write
#undef plat_fs_list
#undef plat_sleep_ms
#undef plat_fs_busy_reason

#define USER "00000000000000020000000000000001"
static char top[1000], self[1000];

// ---- made-up saves: which files generation g has and what is in them
enum { FILES = 6 };
static const char *const name_of[FILES] = {"slot_00/progress.sav", "slot_00/caption.sav", "slot_01/progress.sav", "album/00/picture", "option.sav", "extra/deep/file"};
static int file_there(int i, int g) { return i != 5 || g % 2; }                 // a folder that comes and goes
static int file_gen(int i, int g) { return i == 2 ? g / 3 : i == 3 ? 0 : g; }   // slot_01 changes at times, the picture never
static size_t file_size(int i, int g) { return i == 0 ? 30000u + 77u * (unsigned)g : i == 4 && g % 4 == 0 ? 0 : 900u + 13u * (unsigned)(file_gen(i, g) % 7); }
static uint8_t *file_bytes(int i, int g) {
    static uint8_t b[1 << 18];
    uint64_t seed = 0x9E3779B97F4A7C15ull * (uint64_t)(file_gen(i, g) * FILES + i + 1);
    size_t n = file_size(i, g);
    for (size_t k = 0; k < n; k += 4) { uint32_t v = t_rand(&seed); memcpy(b + k, &v, 4); }
    memcpy(b, &g, i == 0 ? 4 : 0);
    return b;
}
static void put_save(const char *folder, int g) {   // as the game does: it writes all its files, most of them anew
    for (int i = 0; i < FILES; i++) {
        char p[1400];
        snprintf(p, sizeof p, "%s/%s", folder, name_of[i]);
        if (!file_there(i, g)) {
            snprintf(p, sizeof p, "%s/extra", folder);
            char *stuck;
            delete_once(p, &stuck);
            continue;
        }
        char *end = strrchr(p, '/');
        *end = 0, tree_make(p), *end = '/';
        plat_file_write(p, file_bytes(i, g), file_size(i, g));
    }
}
// The generation a folder holds, whole and with nothing else in it; 0 for an empty folder, -1 for anything else.
static int gen_of(const char *folder) {
    char p[1400];
    uint64_t n = 0;
    TreeHash h;
    if (tree_hash(folder, &h)) return -1;
    if (!h.files) return 0;
    snprintf(p, sizeof p, "%s/%s", folder, name_of[0]);
    uint8_t *b = plat_file_read(p, &n);
    int g = 0;
    if (b && n > 4) memcpy(&g, b, 4);
    free(b);
    if (g <= 0) return -1;
    int files = 0;
    for (int i = 0; i < FILES; i++) {
        if (!file_there(i, g)) continue;
        files++;
        snprintf(p, sizeof p, "%s/%s", folder, name_of[i]);
        size_t want = file_size(i, g);
        if (!want) { if (plat_file_size(p)) return -1; continue; }
        b = plat_file_read(p, &n);
        int ok = b && n == want && !memcmp(b, file_bytes(i, g), want);
        free(b);
        if (!ok) return -1;
    }
    return files == h.files ? g : -1;
}

// ---- processes
#ifdef _WIN32
typedef intptr_t Process;
#else
typedef pid_t Process;
#endif
static Process run(const char *what, const char *profile, int mode, int gen, int at) {
    static PlatMutex one = PLAT_MUTEX_INIT;
    char m[16], g[16], k[16];
    snprintf(m, sizeof m, "%d", mode), snprintf(g, sizeof g, "%d", gen), snprintf(k, sizeof k, "%d", at);
    plat_mutex_lock(&one);
#ifdef _WIN32
    char exe[1010], prof[1300];
    snprintf(exe, sizeof exe, "\"%s\"", self), snprintf(prof, sizeof prof, "\"%s\"", profile);
    Process p = _spawnl(_P_NOWAIT, self, exe, what, prof, m, g, k, NULL);
#else
    Process p = -1;
    char *argv[] = {self, (char *)what, (char *)profile, m, g, k, NULL};
    posix_spawn(&p, self, NULL, NULL, argv, environ);
#endif
    plat_mutex_unlock(&one);
    return p;
}
static int ended(Process p) {
    int code = -1;
#ifdef _WIN32
    DWORD c;
    WaitForSingleObject((HANDLE)p, INFINITE);
    if (GetExitCodeProcess((HANDLE)p, &c)) code = (int)c;
    CloseHandle((HANDLE)p);
#else
    waitpid(p, &code, 0);
    code = WIFSIGNALED(code) ? KILLED : WEXITSTATUS(code);
#endif
    return code;
}
static void stop(Process p) {
#ifdef _WIN32
    TerminateProcess((HANDLE)p, KILLED);
#else
    kill(p, SIGKILL);
#endif
}

// What a started copy of this program does. The modes: 0 as usual, 1 the committed save is a link, 2 it is on another
// volume, 3 a file of the committed save is open elsewhere.
enum { MODES = 4 };
static void set_mode(int mode) { other_volume = mode == 2, refuse = mode == 3 ? "/save/" USER : NULL; }
static int child(char **v) {
    int gen = atoi(v[4]), at = atoi(v[5]);
    SaveStore s;
    if (!strcmp(v[1], "commit")) {   // a run of the game that saves once and ends at change `at` of that commit
        set_mode(atoi(v[3]));
        save_store_open(&s, v[2], USER, "1.4.3");
        save_store_make_work(&s);
        put_save(save_store_work(&s), gen);
        changes = 0, end_at = at;
        SaveCommit c = save_store_commit(&s);
        if (c.result != SAVE_NEW) return 3;
        save_store_settle(&s);
        return 0;
    }
    if (!strcmp(v[1], "start")) {   // a start of the game that ends at change `at`
        set_mode(atoi(v[3]) == 3 ? 0 : atoi(v[3]));
        end_at = at;
        save_store_open(&s, v[2], USER, "1.4.3");
        return 0;
    }
    if (!strcmp(v[1], "blind")) {   // a start that cannot list save-tx
        t_list_fail = 1;
        save_store_open(&s, v[2], USER, "1.4.3");
        return 0;
    }
    for (set_mode(atoi(v[3])), save_store_open(&s, v[2], USER, "1.4.3"), save_store_make_work(&s);; gen++) {   // "on": saves without end
        put_save(save_store_work(&s), gen);
        if (save_store_commit(&s).result != SAVE_NEW) return 3;
        save_store_settle(&s);
    }
}

static void profile_path(char *out, size_t cap, const char *what, int a, int b) { snprintf(out, cap, "%s/%s-%d-%d", top, what, a, b); }
static void new_profile(const char *profile, int mode) {
    char p[1400], q[1400];
    snprintf(p, sizeof p, "%s/save", profile);
    CHECK(!tree_make(p), "profile");
    if (mode != 1) return;
    snprintf(q, sizeof q, "%s/elsewhere", profile), snprintf(p, sizeof p, "%s/save/" USER, profile);
    CHECK(!tree_make(q), "the save's own folder");
#ifdef _WIN32
    char c[3000];
    snprintf(c, sizeof c, "mklink /J \"%s\" \"%s\" >nul", p, q);
    for (char *w = c + 10; *w; w++) if (*w == '/' && w[-1] != ' ') *w = '\\';
    CHECK(!system(c), "%s", c);
#else
    CHECK(!symlink(q, p), "link");
#endif
}

// The next start: what it finds must be whole, the same after one more start, with nothing half done left over.
static int look(const char *profile, int mode, const char *when) {
    SaveStore s;
    set_mode(mode == 3 ? 0 : mode);
    end_at = -1, fail_from = -1, fail_to = 0;
    save_store_open(&s, profile, USER, "1.4.3");
    int g = gen_of(save_store_newest(&s));
    CHECK(g >= 0, "%s, mode %d: the save is not whole\n%s", when, mode, t_log);
    CHECK(!s.ready && g == gen_of(save_store_committed(&s)), "%s, mode %d: a commit still waits", when, mode);
    TreeList l;
    tree_list(s.folder[TX], &l);
    CHECK(!l.count, "%s, mode %d: %s is left in save-tx", when, mode, l.count ? l.entry[0].name : "");
    tree_list_free(&l);
    if (mode == 1) CHECK(plat_fs_kind(save_store_committed(&s)) == PLAT_FS_LINK, "%s: the link is gone", when);
    tree_list(s.backups.folder, &l);
    for (int i = 0; i < l.count; i++) {
        char *b = tree_join(s.backups.folder, l.entry[i].name);
        int was = gen_of(b);
        CHECK(was >= 0 && was <= g, "%s, mode %d: backup %s holds %d, the save %d", when, mode, l.entry[i].name, was, g);
        free(b);
    }
    CHECK(l.count <= 7, "%d backups", l.count);   // three of each kind, and one a crash left to delete
    tree_list_free(&l);
    save_store_close(&s);
    refuse = NULL, other_volume = 0;
    return g;
}
static int replaced_by_commit(const SaveStore *s, int gen) {   // a backup made by a commit holds this generation
    TreeList l;
    int found = 0;
    tree_list(s->backups.folder, &l);
    for (int i = 0; i < l.count; i++) {
        char *b = tree_join(s->backups.folder, l.entry[i].name);
        found |= strstr(l.entry[i].name, "-commit") && gen_of(b) == gen;
        free(b);
    }
    tree_list_free(&l);
    return found;
}
static int count_of(const char *profile, const char *name) {
    char p[1400];
    snprintf(p, sizeof p, "%s/%s", profile, name);
    TreeList l;
    tree_list(p, &l);
    int n = l.count;
    tree_list_free(&l);
    return n;
}

// ---- a crash at every change of a commit, and at every change of the start after it
static volatile int32_t next_job;
static struct { int mode, step, recover, gen; } job[4000];
static int jobs;
static int job_code[4000];
static void copy_profile(int j) {   // a profile with generation 1 committed, made once per mode
    char from[1300], to[1300], a[1400], b[1400];
    profile_path(from, sizeof from, "first", job[j].mode, 0);
    profile_path(to, sizeof to, "crash", job[j].mode, job[j].step * 1000 + job[j].recover + 1);
    new_profile(to, job[j].mode);
    TreeCopy c = {0};
    snprintf(a, sizeof a, "%s/%s", from, job[j].mode == 1 ? "elsewhere" : "save/" USER), snprintf(b, sizeof b, "%s/%s", to, job[j].mode == 1 ? "elsewhere" : "save/" USER);
    if (job[j].mode == 1) tree_delete(b, 0, NULL);
    CHECK(!tree_copy(a, b, &c), "copy %s", b);
    snprintf(a, sizeof a, "%s/save-backup", from), snprintf(b, sizeof b, "%s/save-backup", to);
    CHECK(!tree_copy(a, b, &c), "copy %s", b);
}
static void crash_worker(void *arg) {
    (void)arg;
    for (int j; (j = plat_inc32(&next_job) - 1) < jobs;) {
        char p[1300];
        profile_path(p, sizeof p, "crash", job[j].mode, job[j].step * 1000 + job[j].recover + 1);
        copy_profile(j);
        int code = ended(run("commit", p, job[j].mode, 2, job[j].step));
        if (code == KILLED && job[j].recover >= 0) code = 1000 + ended(run("start", p, job[j].mode, 0, job[j].recover));
        job_code[j] = code;
        job[j].gen = ended(run("look", p, job[j].mode, job[j].step, job[j].recover)) - 100;
        tree_delete(p, 0, NULL);
    }
}
static void run_jobs(void) {
    PlatThread *t[12];
    next_job = 0;
    for (int i = 0; i < 12; i++) t[i] = plat_thread_new(crash_worker, NULL, "crash");
    for (int i = 0; i < 12; i++) plat_thread_join(t[i]);
}
static void crashes(int m) {
    int olds = 0, news = 0, later = 0, steps = 0;
    {
        char p[1300];
        profile_path(p, sizeof p, "first", m, 0);
        new_profile(p, m);
        CHECK(!ended(run("commit", p, m == 3 ? 0 : m, 1, -1)) && look(p, m, "the first save") == 1, "mode %d: the first save", m);
        SaveStore s;
        set_mode(m);
        save_store_open(&s, p, USER, "1.4.3"), save_store_make_work(&s), put_save(save_store_work(&s), 1);
        CHECK(save_store_commit(&s).result == SAVE_SAME, "mode %d: the same bytes are no new save", m);
        put_save(save_store_work(&s), 2), changes = 0;   // how many changes a commit makes
        save_store_commit(&s), save_store_settle(&s), steps = changes;
        CHECK(m == 3 || replaced_by_commit(&s, 1), "mode %d: the replaced save is among the backups", m);
        save_store_close(&s);
        set_mode(0);
        CHECK(!tree_delete(p, 0, NULL), "delete");
        new_profile(p, m), ended(run("commit", p, m == 3 ? 0 : m, 1, -1));
    }
    jobs = 0;
    for (int k = 0; k < steps + 2; k++) job[jobs].mode = m, job[jobs].step = k, job[jobs++].recover = -1;
    run_jobs();
    for (int j = 0; j < jobs; j++) {
        int g = job[j].gen;
        char when[60];
        snprintf(when, sizeof when, "ended at change %d", job[j].step);
        CHECK(job_code[j] == KILLED || job_code[j] == 0, "%s, mode %d: exit %d", when, m, job_code[j]);
        CHECK(g >= 0, "%s, mode %d: see above", when, m);
        if (job_code[j] == KILLED) {
            CHECK(g == 1 || g == 2, "%s, mode %d: generation %d", when, m, g);
            CHECK(!(g == 1 && news), "%s, mode %d: the old save after the new one was there", when, m);
            olds += g == 1, news += g == 2;
        } else CHECK(g == 2, "mode %d: not saved, generation %d", m, g);
    }
    CHECK(olds > 12 && news > (m == 3 ? 0 : 3) && olds + news == steps, "mode %d: %d changes, %d old, %d new", m, steps, olds, news);

    // the start after a crash is ended too: the crash at some changes, the start at some of its own
    jobs = 0;
    for (int k = olds - 3; k < steps; k += 1 + (steps > 40) * 2)
        for (int r = 0; r < 48; r += steps > 40 ? 9 : 4) job[jobs].mode = m, job[jobs].step = k, job[jobs++].recover = r + k % (steps > 40 ? 9 : 4);
    run_jobs();
    for (int j = 0; j < jobs; j++) {
        char when[80];
        snprintf(when, sizeof when, "ended at change %d, the next start at %d", job[j].step, job[j].recover);
        CHECK(job_code[j] == 1000 + KILLED || job_code[j] == 1000, "%s, mode %d: exit %d", when, job[j].mode, job_code[j]);
        int g = job[j].gen, want = job[j].step < olds ? 1 : 2;
        CHECK(g == want, "%s, mode %d: generation %d, not %d", when, job[j].mode, g, want);
        later += job_code[j] == 1000 + KILLED;
    }
    CHECK(later > 10, "%d starts were ended", later);
    printf("mode %d: ended at each of %d changes of a commit, and %d times in the start after it\n", m, steps, later);
}

// ---- ended from outside at any moment, over and over on one profile
static void outside(void *arg) {
    int n = (int)(intptr_t)arg, last = 0;
    uint64_t seed = 77 + (uint64_t)n;
    char p[1300];
    profile_path(p, sizeof p, "outside", n, 0);
    for (int k = 0; k < 14 || (last < 2 && k < 100); k++) {   // a busy computer gets to fewer saves in the time
        Process r = run("on", p, n % MODES, last + 1, 0);
        plat_sleep_ms(20 + t_rand(&seed) % 700 + (k > 14 ? 100 * (k - 14) : 0));
        stop(r);
        int code = ended(r);
        r = run("look", p, n % MODES, 0, 0);   // in a process of its own: the test's switches are one for all threads
        int g = ended(r) - 100;
        CHECK(code == KILLED && g >= last, "profile %d, time %d: exit %d, generation %d after %d", n, k, code, g, last);
        if (g >= last) last = g;
        if (last > 120) break;
    }
    job[n].step = last;
}
static void any_moment(int unused) {
    (void)unused;
    PlatThread *t[8];
    int saves = 0;
    for (int i = 0; i < 8; i++) {
        char p[1300];
        profile_path(p, sizeof p, "outside", i, 0);
        new_profile(p, i % MODES);
        t[i] = plat_thread_new(outside, (void *)(intptr_t)i, "outside");
    }
    for (int i = 0; i < 8; i++) plat_thread_join(t[i]), saves += job[i].step;
    CHECK(saves > 15, "%d saves", saves);
    printf("ended from outside, over and over, during %d saves\n", saves);
}

// ---- changes to the disk that fail: the save stays whole, the next commit makes up for it
static void failures(int m) {
    int refused = 0, waited = 0;
    {
        char p[1300];
        profile_path(p, sizeof p, "fail", m, 0);
        new_profile(p, m);
        SaveStore s;
        set_mode(m);
        save_store_open(&s, p, USER, "1.4.3");
        save_store_make_work(&s);
        int gen = 1, k = 0, over = 0;
        put_save(save_store_work(&s), gen), save_store_commit(&s), save_store_settle(&s);
        for (; !over; k++) {
            int was = gen_of(save_store_newest(&s)), len = 1 + (k % 3) * 40;
            CHECK(was == gen, "mode %d: generation %d, not %d", m, was, gen);
            put_save(save_store_work(&s), ++gen);
            changes = 0, fail_from = k, fail_to = k + len, fail_code = k % 2 ? PLAT_FS_BUSY : PLAT_FS_ERROR;
            SaveCommit c = save_store_commit(&s);
            int now = gen_of(save_store_newest(&s));
            CHECK(c.result != SAVE_SAME && now == (c.result == SAVE_NEW ? gen : was), "mode %d, changes %d to %d fail: result %d, generation %d after %d", m, k, fail_to, c.result, now, was);
            int in_place = c.result == SAVE_NEW && save_store_settle(&s);
            now = gen_of(save_store_newest(&s));
            CHECK(now == (c.result == SAVE_NEW ? gen : was) && in_place == (c.result == SAVE_NEW && !s.ready), "mode %d, changes %d to %d fail while settling: generation %d after %d", m, k, fail_to, now, was);
            refused += c.result == SAVE_FAILED, waited += c.result == SAVE_NEW && !in_place;
            over = changes <= k;
            fail_from = -1, fail_to = 0;
            c = save_store_commit(&s);
            CHECK(c.result == (now == gen ? SAVE_SAME : SAVE_NEW) && save_store_settle(&s) && !s.ready && gen_of(save_store_committed(&s)) == gen,
                  "mode %d, after changes %d to %d failed: result %d, generation %d, not %d", m, k, k + len, c.result, gen_of(save_store_committed(&s)), gen);
        }
        save_store_close(&s);
        CHECK(look(p, m, "after failures") == gen && k > 30, "mode %d: the last save, %d", m, k);
    }
    CHECK(refused > 10 && waited > 1, "%d refused, %d waited", refused, waited);
    printf("changes that fail: %d commits refused, %d waited\n", refused, waited);
}

// ---- another program holds files
static void held_files(int unused) {
    (void)unused;
    char p[1300];
    profile_path(p, sizeof p, "held", 0, 0);
    new_profile(p, 0);
    SaveStore s;
    save_store_open(&s, p, USER, "1.4.3"), save_store_make_work(&s);
    put_save(save_store_work(&s), 1), save_store_commit(&s), save_store_settle(&s);
    refuse = "/save/" USER;   // the committed save
    for (int g = 2; g < 5; g++) {
        put_save(save_store_work(&s), g);
        CHECK(save_store_commit(&s).result == SAVE_NEW && !save_store_settle(&s) && s.ready && gen_of(save_store_newest(&s)) == g && gen_of(save_store_committed(&s)) == 1, "a commit waits");
        CHECK(count_of(p, "save-tx") == 2, "it and the working copy: %d", count_of(p, "save-tx"));
    }
    save_store_drop_work(&s), save_store_make_work(&s);
    CHECK(gen_of(save_store_work(&s)) == 4, "the game gets the one that waits");
    char extra[1500];
    snprintf(extra, sizeof extra, "%s/left.sav", save_store_work(&s));
    CHECK(plat_file_write(extra, "x", 1), "a file of a working copy that was not all deleted");
    save_store_make_work(&s);
    CHECK(plat_fs_kind(extra) == PLAT_FS_MISSING && gen_of(save_store_work(&s)) == 4, "does not get into the save");
    save_store_close(&s);
    save_store_open(&s, p, USER, "1.4.3");
    CHECK(s.ready && gen_of(save_store_newest(&s)) == 4, "also after a start");
    // now a file of the commit that waits is held, and the committed save is free: the next commit must not become the
    // committed save while the older one is there, or a start would take the older one for the newest save
    refuse = "ready-0000000004";
    save_store_make_work(&s), put_save(save_store_work(&s), 5);
    CHECK(save_store_commit(&s).result == SAVE_NEW && !save_store_settle(&s) && gen_of(save_store_newest(&s)) == 5, "two commits wait");
    save_store_close(&s), save_store_open(&s, p, USER, "1.4.3");
    CHECK(gen_of(save_store_newest(&s)) == 5, "generation %d after a start", gen_of(save_store_newest(&s)));
    save_store_close(&s);
    refuse = NULL;
    CHECK(look(p, 0, "nothing is held any more") == 5, "the newest");

    // the commit itself is held when its turn comes: the save it was to replace is put back
    save_store_open(&s, p, USER, "1.4.3"), save_store_make_work(&s);
    refuse = "/save-tx/ready-";
    put_save(save_store_work(&s), 6);
    CHECK(save_store_commit(&s).result == SAVE_NEW && !save_store_settle(&s) && gen_of(save_store_committed(&s)) == 5 && gen_of(save_store_newest(&s)) == 6, "back in its place");
    refuse = NULL;
    CHECK(save_store_settle(&s) && gen_of(save_store_committed(&s)) == 6, "and replaced later");
    put_save(save_store_work(&s), 5), save_store_commit(&s), save_store_settle(&s), save_store_close(&s);

    // the backups are held: the save goes on, one save may be missing there
    save_store_open(&s, p, USER, "1.4.3"), save_store_make_work(&s);
    refuse = "/save-tx/old";
    put_save(save_store_work(&s), 6);
    CHECK(save_store_commit(&s).result == SAVE_NEW && save_store_settle(&s) && gen_of(save_store_committed(&s)) == 6 && tree_exists(s.folder[OLD]), "old stays for now");
    put_save(save_store_work(&s), 7);
    CHECK(save_store_commit(&s).result == SAVE_NEW && !save_store_settle(&s) && gen_of(save_store_newest(&s)) == 7, "its name is taken");
    refuse = NULL;
    CHECK(save_store_settle(&s) && gen_of(save_store_committed(&s)) == 7, "free again");
    save_store_close(&s);
    refuse = NULL;
    save_store_open(&s, p, USER, "1.4.3");
    CHECK(gen_of(save_store_committed(&s)) == 7, "the newest");
    save_store_close(&s);
}

// ---- what other builds leave, and what players do to the folders
static void put_at(const char *profile, const char *name, int g) {
    char p[1400];
    snprintf(p, sizeof p, "%s/%s", profile, name);
    CHECK(!tree_make(p), "make %s", p), put_save(p, g);
}
static void left_over(int unused) {
    (void)unused;
    static const struct { const char *what; const char *name[5]; int gen[5], want; } t[] = {
        {"a new player", {0}, {0}, 0},
        {"only a save", {"save/" USER}, {4}, 4},
        {"an unfinished copy of an older build", {"save/" USER, "save-tx/new"}, {4, 5}, 4},
        {"the oldest build, which renamed the save away first", {"save-tx/new", "save-tx/old"}, {5, 4}, 5},
        {"and had not made the copy", {"save-tx/old"}, {4}, 4},
        {"a finished commit", {"save/" USER, "save-tx/ready-0000000001"}, {4, 5}, 5},
        {"with the save renamed away", {"save-tx/old", "save-tx/ready-0000000001"}, {4, 5}, 5},
        {"some finished commits", {"save/" USER, "save-tx/ready-0000000009", "save-tx/ready-0000000011", "save-tx/ready-0000000010"}, {1, 2, 4, 3}, 4},
        {"names that are none", {"save/" USER, "save-tx/ready-9", "save-tx/ready-00000000009", "save-tx/ready-4294967297", "save-tx/ready-0000000003-old"}, {5, 1, 2, 3, 4}, 5},
        {"a change in place not begun", {"save/" USER, "save-tx/inplace", "save-tx/ready-0000000001"}, {4, 4, 5}, 5},
        {"a change in place half done", {"save/" USER, "save-tx/inplace", "save-tx/ready-0000000001", "save-tx/backup-staging"}, {-1, 4, 5, 3}, 5},
        {"a change in place done", {"save/" USER, "save-tx/inplace", "save-tx/applied"}, {5, 4, 5}, 5},
        {"and its backup made", {"save/" USER, "save-tx/old", "save-tx/applied"}, {5, 4, -1}, 5},
        {"a working copy", {"save/" USER, "save-tx/work"}, {5, 6}, 5},
        {"an unfinished copy and no save", {"save-tx/staging", "save-tx/old"}, {5, 4}, 4},
        {"a new player's unfinished first save", {"save-tx/staging"}, {-1}, 0},
        {"a staging copy with a commit that waits", {"save/" USER, "save-tx/staging", "save-tx/ready-0000000002"}, {3, 5, 4}, 4},
    };
    for (size_t i = 0; i < sizeof t / sizeof *t; i++) {
        char p[1300], q[1400];
        profile_path(p, sizeof p, "left", (int)i, 0);
        for (int k = 0; k < 5 && t[i].name[k]; k++) {
            put_at(p, t[i].name[k], abs(t[i].gen[k]) == 1 && t[i].gen[k] < 0 ? 3 : t[i].gen[k]);
            if (t[i].gen[k] < 0) snprintf(q, sizeof q, "%s/%s/%s", p, t[i].name[k], name_of[1]), plat_fs_unlink(q);   // not whole
        }
        SaveStore s;
        save_store_open(&s, p, USER, "1.4.3");
        CHECK(gen_of(save_store_committed(&s)) == t[i].want && !s.ready, "%s: generation %d, not %d", t[i].what, gen_of(save_store_committed(&s)), t[i].want);
        save_store_make_work(&s), put_save(save_store_work(&s), 8);
        CHECK(save_store_commit(&s).result == SAVE_NEW && save_store_settle(&s) && gen_of(save_store_committed(&s)) == 8, "%s: the next save", t[i].what);
        // the player deletes the save or the backups while the game runs
        CHECK(!tree_delete(i % 2 ? s.folder[SAVE] : s.backups.folder, 0, NULL), "delete");
        put_save(save_store_work(&s), 9);
        CHECK(save_store_commit(&s).result == SAVE_NEW && save_store_settle(&s) && gen_of(save_store_committed(&s)) == 9, "%s: a save after a folder was deleted", t[i].what);
        save_store_close(&s);
        if (!strstr(t[i].what, "names")) CHECK(look(p, 0, t[i].what) == 9, "%s: a start after it", t[i].what);
    }
}

// ---- a folder that cannot be listed: nothing may be decided by half a listing
static void blind(int unused) {
    (void)unused;
    char p[1300];
    profile_path(p, sizeof p, "blind", 0, 0);
    put_at(p, "save/" USER, 1), put_at(p, "save-tx/ready-0000000001", 2), put_at(p, "save-tx/ready-0000000002", 3);
    CHECK(ended(run("blind", p, 0, 0, 0)) == 9, "a start stops the game");
    CHECK(count_of(p, "save-tx") == 2 && look(p, 0, "after a start that could not list") == 3, "and changed nothing");
    SaveStore s;
    save_store_open(&s, p, USER, "1.4.3"), save_store_make_work(&s), put_save(save_store_work(&s), 4);
    t_list_fail = 1;
    CHECK(save_store_commit(&s).result == SAVE_FAILED && !s.ready, "a commit is refused");
    t_list_fail = 0;
    CHECK(gen_of(save_store_newest(&s)) == 3 && save_store_commit(&s).result == SAVE_NEW, "the next one goes through");
    t_list_fail = 1;
    CHECK(!save_store_settle(&s) && s.ready, "older commits cannot be ruled out: it waits");
    t_list_fail = 0;
    CHECK(save_store_settle(&s) && gen_of(save_store_committed(&s)) == 4, "until they can");
    save_store_close(&s);
}

// ---- the quick save's copy
static void copies(int unused) {
    (void)unused;
    char p[1300], to[1400], q[1500];
    profile_path(p, sizeof p, "copy", 0, 0), snprintf(to, sizeof to, "%s/quick/slot", p), snprintf(q, sizeof q, "%s/quick", p);
    CHECK(!tree_make(q), "make");
    SaveStore s;
    save_store_open(&s, p, USER, "1.4.3"), save_store_make_work(&s);
    int have = 0, k = 0;
    TreeHash h[2], now;
    for (int g = 1; g <= 2; g++) {
        put_save(save_store_work(&s), g), save_store_commit(&s);
        snprintf(q, sizeof q, "%s/slot_00", save_store_newest(&s)), tree_hash(q, &h[g - 1]);
        save_store_settle(&s);
        CHECK(save_store_copy_out(&s, "slot_00", to) && !tree_hash(to, &now) && !strcmp(now.hex, h[g - 1].hex) && count_of(p, "quick") == 1, "copy %d", g);
    }
    CHECK(plat_fs_links((snprintf(q, sizeof q, "%s/progress.sav", to), q)) == 1, "a copy is no link");
    CHECK(!save_store_copy_out(&s, "slot_07", to) && !save_store_copy_out(&s, "", to) && !save_store_copy_out(&s, "..", to) && !save_store_copy_out(&s, "slot_00/x", to) &&
          !save_store_copy_out(&s, "option.sav", to) && !tree_hash(to, &now) && !strcmp(now.hex, h[1].hex), "what is no folder of the save");
    // slot_00 is generation 2; replace a copy of slot_01 by it, with every change failing in turn
    for (int over = 0; !over; k++) {
        TreeHash was;
        CHECK(save_store_copy_out(&s, "slot_01", to) && !tree_hash(to, &was), "slot_01");
        int first = k / 2;   // it alone, then all from it
        changes = 0, fail_from = first, fail_to = k % 2 ? 1 << 30 : first + 1, fail_code = PLAT_FS_ERROR;
        int ok = save_store_copy_out(&s, "slot_00", to);
        over = changes <= first, fail_from = -1, fail_to = 0;
        CHECK(k % 2 || tree_exists(to), "change %d alone fails: the copy is in its place at once", first);
        CHECK(save_store_restore_copy(to) && !tree_hash(to, &now) && !strcmp(now.hex, ok ? h[1].hex : was.hex), "change %d fails: %s", first, ok ? "told as done" : "the copy before it is gone");
        have += ok;
    }
    CHECK(have > 1 && k > 10, "%d of %d", have, k);
    // a crash between the two renames, and one that left half a copy
    char old[1500], fresh[1500];
    snprintf(old, sizeof old, "%s.old", to), snprintf(fresh, sizeof fresh, "%s.new", to);
    CHECK(!tree_move(to, old, 0) && !plat_fs_mkdir(fresh) && save_store_restore_copy(to) && !tree_hash(to, &now) && !strcmp(now.hex, h[1].hex) && tree_exists(fresh) && !tree_exists(old), "restore");
    CHECK(!tree_delete(to, 0, NULL) && save_store_restore_copy(to) && !tree_exists(to) && tree_exists(fresh), "half a copy is never taken");
    CHECK(save_store_copy_out(&s, "slot_00", to) && count_of(p, "quick") == 1, "and cleared away");
    CHECK(!tree_delete(to, 0, NULL) && plat_file_write(to, "x", 1) && !save_store_restore_copy(to) && !save_store_copy_out(&s, "slot_00", to) && plat_file_size(to) == 1, "a file in its place stays");
    CHECK(!plat_fs_unlink(to) && plat_file_write(old, "x", 1) && !save_store_restore_copy(to) && !save_store_copy_out(&s, "slot_00", to) && plat_file_size(old) == 1, "nor is a file under the old copy's name replaced");
    save_store_close(&s);
}

int main(int argc, char **argv) {
    CHECK(plat_exe_path(self, sizeof self), "the test's folder");
    strcpy(top, self);
    char *end = plat_last_sep(top);
    strcpy(end ? end + 1 : top, "saves");
    for (char *c = top; *c; c++) if (*c == '\\') *c = '/';
    if (argc == 6 && !strcmp(argv[1], "look")) {
        char when[80];
        snprintf(when, sizeof when, "ended at change %s, the next start at %s", argv[4], argv[5]);
        int g = look(argv[2], atoi(argv[3]), when);
        return t_fails ? 1 : 100 + g;
    }
    if (argc == 6 && strcmp(argv[1], "part")) return child(argv);
    static const struct { const char *name; void (*run)(int); int arg; } part[] = {
        {"crashes, as usual", crashes, 0}, {"crashes, the save is a link", crashes, 1}, {"crashes, the save on another volume", crashes, 2}, {"crashes, the save held", crashes, 3},
        {"failing changes, as usual", failures, 0}, {"failing changes, the save is a link", failures, 1}, {"failing changes, the save on another volume", failures, 2},
        {"ends from outside", any_moment, 0}, {"held files", held_files, 0}, {"left-overs", left_over, 0}, {"no listing", blind, 0}, {"quick save", copies, 0},
    };
    enum { PARTS = sizeof part / sizeof *part };
    int only = argc == 6 ? atoi(argv[3]) : -1;
    if (only >= 0) return part[only].run(part[only].arg), t_result(part[only].name);
    Process p[PARTS];
    int bad = 0;
    for (int i = 0; i < PARTS; i++) p[i] = run("part", top, i, 0, 0);
    for (int i = 0; i < PARTS; i++) bad |= ended(p[i]);
    return printf("the save on the disk: %s\n", bad ? "FAILED" : "ok"), bad != 0;
}
