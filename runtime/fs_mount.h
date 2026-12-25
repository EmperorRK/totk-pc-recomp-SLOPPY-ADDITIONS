// The names files are reached by: "<mount>:/<folder>/<file>". One table holds every mount, the RomFS's names and the
// folders of the profile alike, and one function says what a path of the game means.
#pragma once
#include <stddef.h>
#include <stdint.h>

// FS_SAVE is the working copy of the save, FS_SAVE_RO the committed one.
enum { FS_NONE, FS_ROM, FS_SAVE, FS_SAVE_RO, FS_TEMP, FS_CACHE, FS_SDCARD };
enum { FS_PATH = 1100, FS_NAME = 32, FS_MOUNTS = 24 };   // the longest path and mount name, their 0 included

// A name the RomFS can hold: not empty, no '\', no empty, "." or ".." part, no '/' at either end.
int fs_path_ok(const char *path);

// 0, FS_R_ALREADY_EXISTS or `invalid`, for a name that is none. folder: what a mount of the profile stands for, NULL for
// the RomFS. The RomFS may be mounted under a name it has.
uint32_t fs_mount_add(const char *name, int kind, const char *folder, uint32_t invalid);
// The kind of what was unmounted, FS_NONE when there was no such mount. The RomFS's first name is the game's and stays.
int fs_mount_remove(const char *name);
int fs_mount_kind(const char *name, size_t length);   // of the mount with the name's first `length` bytes

typedef struct {
    int kind;             // FS_NONE when no mount has the name
    uint32_t error;       // the answer to a call that needs the path: 0, FS_R_INVALID_PATH or FS_R_PATH_NOT_FOUND
    int mount;            // the same number: the same mount
    int slash;            // written with a '/' at its end: names a folder only
    const char *name;     // the part below the mount, "" for its root; points into path
    char path[FS_PATH];   // on the host; in the RomFS the same as name; "" with an error
} FsPlace;
void fs_place(const char *path, FsPlace *out);
