// Whole folders on the host: list, make, copy, compare, hash, move and delete them (dirtree.c). The save store and its
// backups are built on these. Every int is PLAT_FS_OK (0) or the reason (platform.h) unless the line says otherwise.
#pragma once
#include <stddef.h>
#include <stdint.h>

// What a folder holds. kind: PLAT_FS_FILE, PLAT_FS_DIR or PLAT_FS_LINK.
typedef struct { char *name; int kind; uint64_t size; } TreeEntry;
typedef struct { TreeEntry *entry; int count, room; } TreeList;

int tree_list(const char *folder, TreeList *out);   // in the system's order; empty when the listing failed part way
int tree_list_add(const char *name, int kind, uint64_t size, void *list);   // the callback of such a listing
void tree_list_free(TreeList *list);

char *tree_join(const char *folder, const char *name);   // "folder/name", malloc'd
int tree_exists(const char *path);                       // 1: something is there, a link that leads nowhere included
int tree_make(const char *path);                         // the folder and every missing one above it

// Another program (a virus scanner, a sync tool, Explorer) may hold a file for a moment: these try again for up to
// wait_ms. A move survives a power cut once it returned.
int tree_move(const char *from, const char *to, int wait_ms);
// Nothing there is success. Links are removed, not followed. *stuck, if given, gets the first path that would not go
// (malloc'd) or NULL.
int tree_delete(const char *path, int wait_ms, char **stuck);

// A copy of a folder. Links in it are left out. With `like`, a second folder, a file that is byte for byte the one at
// the same place in there becomes a hard link to it: nothing is written for it, so both must never be changed in place.
typedef struct {
    const char *like;       // or NULL
    int durable;            // every file and folder is on the disk at return
    // the answer
    int files, equal;       // files copied, and how many of them equal the one in `like`
    int same;               // the copy holds exactly what `like` holds
    uint64_t written;       // bytes
    char changed[64];       // the first folder at the top that got a file `like` does not have so; "" when none
} TreeCopy;
int tree_copy(const char *from, const char *to, TreeCopy *copy);   // `to` must not exist
int tree_match(const char *from, const char *to, int durable);     // makes the existing folder `to` hold what `from` holds

// SHA-256 over the relative paths, sizes and contents of the files, in name order; times, links, empty folders, and
// a backup's own manifest.json and label.txt at the top, do not count. The Companion computes the same
// (installer/companion/saves.py tree_hash).
typedef struct { char hex[65]; int files; uint64_t bytes; } TreeHash;
int tree_hash(const char *folder, TreeHash *out);
