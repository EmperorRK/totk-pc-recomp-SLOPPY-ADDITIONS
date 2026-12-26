// The save backups in <profile>/save-backup, one folder each, named
//
//   <UTC time>[-<number>]-<reason>      20260131-235959-123-commit, 20260131-235959-123-001-boot
//
// with a manifest.json beside the save's files. The Companion reads and writes the same store
// (installer/companion/manager.py). Reasons: `commit`, the save a commit replaced, and `boot`, the save a start found,
// are made by the game and thinned out by it. `manual`, `pre-edit`, `pre-import`, `pre-restore` and `pre-update` are the
// player's and stay, like every folder with any other name. Old builds left the reason `commit` out.
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef struct {
    const char *folder;   // <profile>/save-backup
    const char *user;     // 32 hex digits: whose save it is
    const char *game;     // the game's version for the manifest, as save_backup_game gives it
} BackupStore;

const char *save_backup_game(int version);   // "1.1.0", "1.2.1", "1.4.3"; "unknown" for any other build

// Moves the folder `save`, a whole save, into the store as a `commit` backup, then deletes the oldest of those beyond
// the setting TOTK_SAVE_BACKUPS (3). 0 when it is still where it was.
int save_backup_take(const BackupStore *store, const char *save);

// At a start: copies the folder `save` into the store as a `boot` backup, unless the newest whole backup of this user,
// whatever its reason, holds the same; then deletes the oldest of those beyond TOTK_SAVE_BOOT_BACKUPS (10; 0: no such
// backups, none deleted). `staging`: a folder beside the store the copy is made in.
void save_backup_start(const BackupStore *store, const char *save, const char *staging);

// What a folder name in the store says.
enum { BACKUP_NOT, BACKUP_COMMIT, BACKUP_START, BACKUP_KEPT };
typedef struct {
    int kind;                    // BACKUP_*; BACKUP_NOT: not a backup's name
    int bare;                    // no reason in the name
    unsigned long long number;   // tells backups of one millisecond apart; 0 when it has none
} BackupName;
BackupName save_backup_name(const char *name);
int save_backup_order(const char *a, const char *b);   // by time, then number, then name; both names must be a backup's
