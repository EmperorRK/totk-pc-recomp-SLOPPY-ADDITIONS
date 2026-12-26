// The save while the game runs (save_live.c): one working copy for all its save mounts, changes from any thread, and
// commits that run on a thread of their own so that the game does not wait 100 ms for the disk. fs.h has the parts the
// rest of the port asks for (fs_save_busy, fs_save_flush, fs_save_commits, the quick save's copies).
#pragma once
#include <stdint.h>

void save_live_open(const char *profile, const char *user);   // once, before the rest
const char *save_live_committed(void);                        // the folder of the committed save

const char *save_live_mount(void);   // the working copy's folder, made at the first of the open mounts
void save_live_unmount(void);        // the last one deletes it, and with it what no commit took

// Around every change to the working copy. A commit copies it between two changes, never in the middle of one, and a
// change that comes while it is being copied waits. A guard takes part once however often it is given, and its change
// ends with the block it stands in:
//
//   SaveChange change SAVE_CHANGE = {0};
//   save_live_change(&change);
typedef struct { int on; } SaveChange;
void save_live_change(SaveChange *change);
void save_live_change_end(SaveChange *change);
#define SAVE_CHANGE __attribute__((cleanup(save_live_change_end)))

void save_live_writing(int files);   // +1: a file of the working copy was opened for writing, -1: it was closed
void save_live_read(void);           // the game reads a slot's progress.sav
void save_live_commit(void);         // makes what the working copy holds now the game's save; done soon after, on another thread
