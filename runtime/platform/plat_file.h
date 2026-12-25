// What plat_file.c asks of each system (plat_file_*.c). Shared by the platform layer's own files only.
#pragma once
#include "platform.h"

// How a file is opened. The KEEP_ flags and ALONE say what other handles may not do meanwhile; only Windows can hold
// them to it.
enum {
    OPEN_READ = 1, OPEN_WRITE = 2,
    OPEN_NEW = 4,          // made by this call, or it fails with PLAT_FS_EXISTS
    OPEN_EMPTY = 8,        // made when missing, emptied when there
    OPEN_ANY = 16,         // made when missing, left as it is when there
    KEEP_CONTENT = 32,     // no other writer
    KEEP_NAME = 64,        // not renamed, replaced or deleted
    OPEN_ALONE = 128,      // no other handle at all
    OPEN_UNCACHED = 256,
};
PlatFile *plat_os_open(const char *path, int how, int *err);   // *err (may be NULL): PLAT_FS_*

// A path's target, links followed. 0 when there is none.
typedef struct { int is_dir; uint64_t size; int64_t mtime; } PlatOsInfo;
int plat_os_info(const char *path, PlatOsInfo *out);

int plat_os_writable(const char *path);                        // 0: there, and the player made it read-only
int plat_os_replace(const char *from, const char *to, int durable);
int plat_os_lock(PlatFile *f, int *busy);                      // the whole file for this handle until it closes; no waiting
extern const int plat_os_folds_case;                           // file names that differ only in case are the same
