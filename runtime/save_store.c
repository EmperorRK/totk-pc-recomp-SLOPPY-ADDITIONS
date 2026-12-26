// The game's save on the disk (save_store.h).
#include "save_store.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dirtree.h"
#include "host.h"
#include "platform/platform.h"

// SAVE: the committed save. The others are in save-tx, under these names.
enum { TX, SAVE, WORK, STAGING, OLD, WHOLE_STAGING, WHOLE, APPLIED };
static const char *const part[] = {[WORK] = "work", [STAGING] = "staging", [OLD] = "old", [WHOLE_STAGING] = "backup-staging", [WHOLE] = "inplace", [APPLIED] = "applied"};
_Static_assert(sizeof part / sizeof *part == sizeof((SaveStore *)0)->folder / sizeof(char *), "SaveStore.folder");

// How long another program may hold a file. The committed save gets less: its commit is safe and can wait.
enum { WAIT_MS = 2000, SWAP_MS = 200 };

const char *save_store_committed(const SaveStore *s) { return s->folder[SAVE]; }
const char *save_store_work(const SaveStore *s) { return s->folder[WORK]; }
const char *save_store_newest(const SaveStore *s) { return s->ready ? s->ready : s->folder[SAVE]; }

// ---- finished commits
// The number of ready-<10 digits>, 0 for any other name.
static uint32_t ready_number(const char *name) {
    if (strncmp(name, "ready-", 6) || strlen(name) != 16 || strspn(name + 6, "0123456789") != 10) return 0;
    unsigned long long n = strtoull(name + 6, NULL, 10);
    return n <= UINT32_MAX ? (uint32_t)n : 0;
}

// Deletes the finished commits below `keep`: a newer one holds all they held. 0 when one is still there. It would be
// taken for the newest save as soon as the newer one is in place, so that has to wait for this.
static int delete_older(SaveStore *s, uint32_t keep) {
    TreeList l;
    if (tree_list(s->folder[TX], &l)) return 0;
    int gone = 1;
    for (int i = 0; i < l.count; i++) {
        uint32_t n = l.entry[i].kind == PLAT_FS_DIR ? ready_number(l.entry[i].name) : 0;
        if (!n || n >= keep) continue;
        char *path = tree_join(s->folder[TX], l.entry[i].name);
        gone &= !tree_delete(path, SWAP_MS, NULL);
        free(path);
    }
    tree_list_free(&l);
    return gone;
}

static void find_ready(SaveStore *s) {
    TreeList l;
    if (tree_list(s->folder[TX], &l)) rt_fatal("fs: %s cannot be listed, so the newest save is not known; nothing was changed", s->folder[TX]);
    for (int i = 0; i < l.count; i++) {
        uint32_t n = l.entry[i].kind == PLAT_FS_DIR ? ready_number(l.entry[i].name) : 0;
        if (n <= s->number) continue;
        free(s->ready);
        s->number = n, s->ready = tree_join(s->folder[TX], l.entry[i].name);
    }
    tree_list_free(&l);
}

// ---- a finished commit into place
static int waits(const SaveStore *s, const char *what) {
    char why[512] = "";
    plat_fs_busy_reason(s->folder[SAVE], why, sizeof why);
    rt_log("fs: save commit: %s (%s); it waits in %s and the next commit or start tries again", what, *why ? why : "a file is in use", s->ready);
    return 0;
}

// Empties OLD into the backups. With `clear` its name is needed now: a save that cannot be moved there is deleted, as a
// newer one exists.
static int retire_old(SaveStore *s, int clear) {
    if (!tree_exists(s->folder[OLD]) || save_backup_take(&s->backups, s->folder[OLD])) return 1;
    rt_log("fs: the replaced save cannot be moved to the backups; %s", clear ? "deleted" : "tried again at the next commit");
    return clear && !tree_delete(s->folder[OLD], WAIT_MS, NULL);
}

// After a change in place: the save from before it becomes a backup, the commit's folder goes.
static int finish_in_place(SaveStore *s) {
    if (!tree_exists(s->folder[APPLIED])) return 1;
    if (tree_exists(s->folder[WHOLE])) {
        if (!retire_old(s, 1) || tree_move(s->folder[WHOLE], s->folder[OLD], WAIT_MS)) return 0;
        retire_old(s, 0);
    }
    return !tree_delete(s->folder[APPLIED], WAIT_MS, NULL);
}

static int settle_in_place(SaveStore *s) {
    char **f = s->folder;
    if (!finish_in_place(s)) return waits(s, "the one before it is not cleared away");
    if (!tree_exists(f[WHOLE])) {   // else a change that broke off goes on: that copy is from before it
        TreeCopy copy = {.durable = 1};
        int error = tree_delete(f[WHOLE_STAGING], WAIT_MS, NULL);
        if (!error) error = tree_exists(f[SAVE]) ? tree_copy(f[SAVE], f[WHOLE_STAGING], &copy) : plat_fs_mkdir(f[WHOLE_STAGING]);
        if (error || tree_move(f[WHOLE_STAGING], f[WHOLE], WAIT_MS)) return waits(s, "the save it replaces cannot be copied");
    }
    if (tree_make(f[SAVE]) || tree_match(s->ready, f[SAVE], 1)) return waits(s, "the committed save cannot be changed");
    if (tree_move(s->ready, f[APPLIED], WAIT_MS)) return waits(s, "it cannot be renamed");
    free(s->ready), s->ready = NULL;
    finish_in_place(s);
    return 1;
}

int save_store_settle(SaveStore *s) {
    char **f = s->folder;
    if (!s->ready) return 1;
    if (!delete_older(s, s->number)) return waits(s, "an older commit cannot be deleted");
    if (tree_exists(f[WHOLE]) || plat_fs_kind(f[SAVE]) == PLAT_FS_LINK) return settle_in_place(s);
    if (!retire_old(s, 1)) return waits(s, "the save before it is in the way");
    int had = tree_exists(f[SAVE]), error = had ? tree_move(f[SAVE], f[OLD], SWAP_MS) : PLAT_FS_OK;
    if (error == PLAT_FS_XDEV) return settle_in_place(s);
    if (error) return waits(s, "the committed save cannot be renamed");
    if (tree_move(s->ready, f[SAVE], WAIT_MS)) {
        if (had) tree_move(f[OLD], f[SAVE], WAIT_MS);
        return waits(s, "it cannot be renamed");
    }
    free(s->ready), s->ready = NULL;
    retire_old(s, 0);
    return 1;
}

// ---- commit
SaveCommit save_store_commit(SaveStore *s) {
    SaveCommit done = {0};
    TreeCopy copy = {.like = save_store_newest(s), .durable = 1};
    char name[32], *ready = NULL;
    int ok = s->number < UINT32_MAX && !tree_delete(s->folder[STAGING], WAIT_MS, NULL) && !tree_copy(s->folder[WORK], s->folder[STAGING], &copy);
    if (ok && !copy.same) {
        snprintf(name, sizeof name, "ready-%010u", s->number + 1);
        ready = tree_join(s->folder[TX], name);
        ok = !tree_move(s->folder[STAGING], ready, WAIT_MS);
    }
    if (ok && ready) free(s->ready), s->ready = ready, s->number++;
    else free(ready), tree_delete(s->folder[STAGING], 0, NULL);
    if (!ok) rt_log("fs: save commit: the working copy cannot be copied (OS error %d); the newest save is what it was", plat_fs_os_error());
    done.result = !ok ? SAVE_FAILED : copy.same ? SAVE_SAME : SAVE_NEW;
    done.files = copy.files, done.equal = copy.equal, done.written = copy.written;
    memcpy(done.changed, copy.changed, sizeof done.changed);
    return done;
}

// ---- the working copy
void save_store_make_work(SaveStore *s) {
    TreeCopy copy = {0};
    int error = tree_delete(s->folder[WORK], WAIT_MS, NULL);
    if (!error) error = tree_copy(save_store_newest(s), s->folder[WORK], &copy);
    if (error) rt_fatal("fs: the working copy of the save cannot be made in %s (OS error %d)", s->folder[WORK], plat_fs_os_error());
    rt_log("host save working copy: %d files, %.1f MiB", copy.files, copy.written / 1048576.0);
}

void save_store_drop_work(SaveStore *s) {
    if (tree_delete(s->folder[WORK], 0, NULL)) rt_log("fs: the working copy of the save is not all deleted; the next start does it");
}

// ---- a start
// Puts in order what a crash left (save_store.h), without a guess: every state it can meet names one newest save.
static void recover(SaveStore *s) {
    char **f = s->folder, *old_staging = tree_join(f[TX], "new"), *stuck = NULL;
    const char *did = "nothing to recover";
    find_ready(s);
    if (!s->ready && !tree_exists(f[SAVE])) {
        const char *last = tree_exists(old_staging) ? old_staging : tree_exists(f[OLD]) ? f[OLD] : NULL;
        if (last && tree_move(last, f[SAVE], WAIT_MS)) rt_fatal("fs: the save in %s cannot be moved to %s", last, f[SAVE]);
        if (last) did = "the committed save was missing; the last whole one is back";
    }
    if (tree_exists(f[STAGING]) || tree_exists(old_staging)) {
        did = "deleted a commit that was not finished";
        if (tree_delete(f[STAGING], WAIT_MS, NULL) || tree_delete(old_staging, WAIT_MS, NULL)) rt_log("fs: an unfinished save commit is not all deleted");
    }
    tree_delete(f[WHOLE_STAGING], WAIT_MS, NULL);
    finish_in_place(s);
    if (s->ready) {
        did = save_store_settle(s) ? "completed a finished commit" : "a finished commit still waits; the game loads it from there";
    } else {
        if (tree_exists(f[OLD])) did = "moved the save a commit replaced to the backups";
        retire_old(s, 0);
    }
    if (tree_exists(f[WORK])) {
        if (tree_delete(f[WORK], WAIT_MS, &stuck)) rt_fatal("fs: the last run's working copy of the save cannot be deleted: %s (OS error %d)", stuck, plat_fs_os_error());
        if (!strcmp(did, "nothing to recover")) did = "deleted the last run's working copy (changes after its last commit)";
    }
    free(old_staging);
    rt_log("host save recovery: %s", did);
}

static void need_folder(const char *path) {
    if (tree_make(path)) rt_fatal("fs: the folder %s cannot be made (OS error %d)", path, plat_fs_os_error());
}

void save_store_open(SaveStore *s, const char *profile, const char *user, const char *game) {
    *s = (SaveStore){0};
    char *saves = tree_join(profile, "save"), *staging;
    s->folder[SAVE] = tree_join(saves, user);
    s->folder[TX] = tree_join(profile, "save-tx");
    for (int i = WORK; i <= APPLIED; i++) s->folder[i] = tree_join(s->folder[TX], part[i]);
    s->backups = (BackupStore){tree_join(profile, "save-backup"), strdup(user), game};
    need_folder(saves), need_folder(s->folder[TX]), need_folder(s->backups.folder);
    recover(s);
    staging = tree_join(s->folder[TX], "boot-staging");
    save_backup_start(&s->backups, save_store_newest(s), staging);
    need_folder(s->folder[SAVE]);   // a new player's; not before recover, to which a missing one says something
    free(saves), free(staging);
}

void save_store_close(SaveStore *s) {
    for (size_t i = 0; i < sizeof s->folder / sizeof *s->folder; i++) free(s->folder[i]);
    free(s->ready), free((char *)s->backups.folder), free((char *)s->backups.user);
    *s = (SaveStore){0};
}

// ---- copies of a folder of the save
static char *beside(const char *path, const char *suffix) {
    size_t n = strlen(path), k = strlen(suffix) + 1;
    char *p = malloc(n + k);
    if (!p) rt_fatal("fs: out of memory for a path");
    memcpy(p, path, n), memcpy(p + n, suffix, k);
    return p;
}

int save_store_restore_copy(const char *to) {
    char *old = beside(to, ".old");
    int kind = plat_fs_kind(to), old_kind = plat_fs_kind(old), ok = kind == PLAT_FS_DIR || kind == PLAT_FS_MISSING;
    if (old_kind != PLAT_FS_DIR && old_kind != PLAT_FS_MISSING) ok = 0;
    // .new may be half a copy, so it is never taken
    if (ok && kind == PLAT_FS_MISSING && old_kind == PLAT_FS_DIR && tree_move(old, to, WAIT_MS)) {
        rt_log("quicksave: the last whole copy cannot be moved back; it stays in %s", old);
        ok = 0;
    }
    free(old);
    return ok;
}

int save_store_copy_out(const SaveStore *s, const char *name, const char *to) {
    if (!*name || *name == '.' || strpbrk(name, "/\\:")) return 0;
    char *from = tree_join(save_store_newest(s), name), *fresh = beside(to, ".new"), *old = beside(to, ".old");
    TreeCopy copy = {.durable = 1};
    int ok = plat_fs_kind(from) == PLAT_FS_DIR && save_store_restore_copy(to) && !tree_delete(fresh, WAIT_MS, NULL) &&
             !tree_delete(old, WAIT_MS, NULL) && !tree_copy(from, fresh, &copy);
    int had = ok && tree_exists(to);
    if (had) ok = !tree_move(to, old, WAIT_MS);
    if (ok && tree_move(fresh, to, WAIT_MS)) {
        ok = 0;
        if (had && tree_move(old, to, WAIT_MS)) rt_log("quicksave: the last whole copy waits in %s", old);
    }
    if (!ok) tree_delete(fresh, 0, NULL);
    else if (had && tree_delete(old, 0, NULL)) rt_log("quicksave: saved; the copy before it is not all deleted: %s", old);
    free(from), free(fresh), free(old);
    return ok;
}
