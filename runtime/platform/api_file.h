// Files and folders (plat_file*.c, plat_busy_win.c). Paths are UTF-8, and both slashes separate folders on Windows.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define PLAT_PATH_MAX 1024   // the bytes the runtime's buffers have for a path

// ---- paths
static inline char *plat_last_sep(const char *path) {   // the last slash of either kind, or NULL
    const char *at = NULL;
    for (; *path; path++)
        if (*path == '/' || *path == '\\') at = path;
    return (char *)at;
}
static inline int plat_path_absolute(const char *path) {   // 1: it means the same from every working folder
#ifdef _WIN32
    int letter = (path[0] | 32) >= 'a' && (path[0] | 32) <= 'z';
    if (letter && path[1] == ':') path += 2;   // "C:x" lies in the drive's working folder
#endif
    return *path == '/' || *path == '\\';
}
int plat_full_path(const char *path, char *out, size_t cap);   // the same from the root on; 0: no room
int plat_temp_dir(char *out, size_t cap);                      // the user's folder for temporary files, without a slash at its end

// ---- whole files by name. 1 stands for success. Links are followed.
int plat_file_exists(const char *path);                                          // 1: a file, not a folder
int plat_dir_exists(const char *path);
int64_t plat_file_size(const char *path);                                        // -1: not there
uint8_t *plat_file_read(const char *path, uint64_t *size);                       // for free(), with a 0 after it; NULL also for an empty one or 1 GiB and more
int plat_file_write(const char *path, const void *data, size_t n);               // over what was there; a crash may leave part of it
int plat_file_write_atomic(const char *path, const void *data, size_t n);        // whoever looks, also after a power cut, finds all of the old or of the new
int plat_file_write_volatile(const char *path, const void *data, size_t n);      // the same, except after a power cut
int plat_file_replace(const char *from, const char *to);                         // gives from the name to, which may exist; on the disk when it returns
int plat_file_flush(const char *path);                                           // what was written to it reaches the disk
int plat_file_truncate(const char *path, uint64_t size);
int plat_file_set_readonly(const char *path, int on);
void plat_file_delete(const char *path);
void plat_file_mkdir_p(const char *path);                                        // a folder and those above it, as far as they are missing
// cb gets the name of each file in a folder that ends in ext, except names that start with a dot, until it returns 0.
// Returns 0 when the folder cannot be read to its end.
int plat_file_list(const char *dir, const char *ext, int (*cb)(const char *name, void *ctx), void *ctx);

// ---- the C library's files
int plat_file_sync(FILE *f);   // what was written to it reaches the disk; 1: it did
#ifdef _WIN32                  // positions past 2 GiB
static inline int plat_fseek64(FILE *f, int64_t off, int whence) { return _fseeki64(f, off, whence); }
static inline int64_t plat_ftell64(FILE *f) { return _ftelli64(f); }
#else
static inline int plat_fseek64(FILE *f, int64_t off, int whence) { return fseeko(f, off, whence); }
static inline int64_t plat_ftell64(FILE *f) { return ftello(f); }
#endif

// ---- one game per profile: the file .totk.lock in the folder, which is made if need be, is locked until this process
// ends. Whether that file exists says nothing, so never delete it: a new one could be locked beside the old.
typedef struct PlatProfileLock PlatProfileLock;
PlatProfileLock *plat_profile_lock(const char *dir, int *busy);   // NULL: not locked; *busy: because another process has it

// ---- a log that others may read while it grows. Threads may write at once and their writes do not mix; what is written
// survives the end of this process, but not of the machine.
typedef struct PlatAppend PlatAppend;
PlatAppend *plat_append_open(const char *path);                     // empties it
int plat_append_write(PlatAppend *f, const void *data, size_t n);   // 1: all of it

// ---- open files, read and written at positions by any number of threads at once
typedef struct PlatFile PlatFile;
PlatFile *plat_file_open(const char *path);               // to read; NULL: it cannot be
PlatFile *plat_file_open_shared(const char *path);        // also while somebody writes to it
PlatFile *plat_file_open_unbuffered(const char *path);    // past the system's cache: positions, sizes and buffers in whole sectors
void plat_file_close(PlatFile *f);
int64_t plat_file_pread(PlatFile *f, void *buf, uint32_t n, uint64_t off);          // bytes, less only at the end; -1: failed; -2: buf is not writable
int64_t plat_file_pwrite(PlatFile *f, const void *buf, uint32_t n, uint64_t off);   // bytes; -1: failed
int plat_file_set_size(PlatFile *f, uint64_t size);                                 // PLAT_FS_
int plat_file_fsync(PlatFile *f);                                                   // 1: it is on the disk
const void *plat_file_map(PlatFile *f);                                             // all of it as memory, for good; NULL: failed

// Tells whether a file is still the one it was: these change when it is written or another takes its place.
typedef struct { uint64_t volume, file_id, size, write_time, create_time; } PlatFileId;
int plat_file_id(PlatFile *f, PlatFileId *out);           // 1: known

// ---- the files behind the game's saves, where it matters why something failed
enum {
    PLAT_FS_OK,
    PLAT_FS_NOT_FOUND,
    PLAT_FS_EXISTS,
    PLAT_FS_NOT_EMPTY,
    PLAT_FS_BUSY,    // somebody has it open; may pass
    PLAT_FS_XDEV,    // from one disk to another
    PLAT_FS_ERROR    // anything else
};
int plat_fs_os_error(void);                               // the system's number for the caller's last failure below
enum { PLAT_FS_MISSING = -1, PLAT_FS_FILE, PLAT_FS_DIR, PLAT_FS_LINK };
int plat_fs_kind(const char *path);                       // one of these; a link is a link, wherever it leads
int plat_fs_is_dir(const char *path);                     // 1 also for a link to a folder
int plat_fs_mkdir(const char *path);
int plat_fs_rmdir(const char *path);                      // an empty folder, or a link to one and not what it leads to
int plat_fs_unlink(const char *path);                     // a file or a link, also a read-only one
int plat_fs_rename(const char *from, const char *to, int durable);   // never over something, tried once. durable: on the disk when it returns
void plat_fs_busy_reason(const char *dir, char *out, size_t cap);    // why a folder will not be renamed: the programs with files in it; may be ""
int plat_fs_link(const char *existing, const char *path); // a second name for a file
int plat_fs_links(const char *path);                      // how many names it has; 0: unknown
PlatFile *plat_fs_open(const char *path, int write, int *err);       // one that exists. *err, unless err is NULL: why not
PlatFile *plat_fs_create(const char *path, int *err);                // one that does not
void plat_fs_sync_dir(const char *path);                  // names that were made or changed in the folder reach the disk
int plat_fs_space(const char *path, uint64_t *free_bytes, uint64_t *total_bytes);    // of its disk, for this user; 0: unknown
int plat_fs_mtime(const char *path, int64_t *posix_seconds);                         // when it was last written; 0: unknown

// cb gets everything in a folder, in no order, until it returns 0. An entry that vanishes meanwhile is left out; any other
// trouble is the result, and what cb got before it is not all there is.
int plat_fs_list(const char *dir, int (*cb)(const char *name, int kind, uint64_t size, void *ctx), void *ctx);
// The same with what plat_file_id would say of each file, without opening it. id is NULL for what is not a file, and where
// the disk's lists and its files do not agree on that, which is tried on the first files.
int plat_fs_list_ids(const char *dir, int (*cb)(const char *name, int kind, const PlatFileId *id, void *ctx), void *ctx);
