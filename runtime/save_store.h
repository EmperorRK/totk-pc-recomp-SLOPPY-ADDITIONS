// The game's save on the disk: what a commit, a crash at any point and the next start do (save_store.c). It knows
// nothing of threads or of nn::fs: one caller at a time (save_live.c).
//
// The game never works on the committed save. It gets a working copy, and a commit turns that into the next committed
// save in one step that either happened or did not:
//
//   <profile>/save/<user>/               the committed save
//   <profile>/save-tx/work/              the working copy; worth nothing after a crash
//   <profile>/save-tx/staging/           a commit being copied from it, not finished
//   <profile>/save-tx/ready-0000000007/  a finished commit that waits to become the committed save. While there is one,
//                                        the one with the highest number is the newest save
//   <profile>/save-tx/old/               the save a commit replaced, on its way to the backups
//
// A commit copies work to staging (files equal to the newest save's become hard links to them) and renames it to
// ready-<n>. From that moment it is the newest save. Then the committed save is renamed to old, ready-<n> takes its
// place, and old goes to the backups. Any of this can fail while another program has a file open: the commit then waits
// as ready-<n>, is still what the game loads, and the next commit or start tries again.
//
// A committed save that is a link, or on another volume, cannot be renamed. Its contents are changed in place instead,
// with a whole copy of it kept until that is done:
//
//   <profile>/save-tx/backup-staging/    that copy being made
//   <profile>/save-tx/inplace/           the whole copy; while it is there, the change in place is not finished
//   <profile>/save-tx/applied/           the commit after its contents are in place, to be deleted
//
// save-tx/new/ is what builds before this one called staging; the oldest renamed the committed save away before it, so
// with no other save there it is one. The Companion leaves a profile alone while a ready-<n> waits.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "save_backup.h"

typedef struct {
    char *folder[8];      // by the enum in save_store.c
    char *ready;          // the finished commit that waits, or NULL
    uint32_t number;      // of the last finished commit this run knows
    BackupStore backups;
} SaveStore;

// The store of a user (32 hex digits) in a profile folder, with whatever a crash left put in order and the backup of
// this start made. Stops the game when that is impossible: playing on would risk the save.
void save_store_open(SaveStore *s, const char *profile, const char *user, const char *game);
void save_store_close(SaveStore *s);                  // frees it; the disk stays as it is

const char *save_store_committed(const SaveStore *s);   // the folder of the committed save
const char *save_store_newest(const SaveStore *s);      // the newest save: that, or the commit that waits

const char *save_store_work(const SaveStore *s);        // the folder of the working copy
void save_store_make_work(SaveStore *s);              // a fresh one of the newest save; stops the game when it cannot
void save_store_drop_work(SaveStore *s);

// The first half of a commit: the working copy becomes the newest save. The game may change its working copy again after
// it. SAVE_SAME: it held nothing new, so there is no new save. SAVE_FAILED: the newest save is what it was.
enum { SAVE_FAILED, SAVE_SAME, SAVE_NEW };
typedef struct { int result, files, equal; uint64_t written; char changed[64]; } SaveCommit;   // the last four as in TreeCopy
SaveCommit save_store_commit(SaveStore *s);
// The second half: puts a commit that waits in place of the committed save. 1 when none waits any more.
int save_store_settle(SaveStore *s);

// A folder of the newest save copied to `to`, which is replaced (the quick save). `to`.new and `to`.old belong to it.
// `to` is always whole: after a crash, save_store_restore_copy brings the previous one back. Both 1 on success.
int save_store_copy_out(const SaveStore *s, const char *name, const char *to);
int save_store_restore_copy(const char *to);
