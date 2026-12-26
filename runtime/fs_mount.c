// Mounts and paths (fs_mount.h).
#include "fs_mount.h"

#include <stdio.h>
#include <string.h>

#include "fs.h"
#include "host.h"
#include "platform/platform.h"

typedef struct { int kind; char name[FS_NAME], folder[FS_PATH]; } Mount;
static Mount mounts[FS_MOUNTS];
static int game_rom = -1;   // the RomFS's first name
static PlatMutex lock = PLAT_MUTEX_INIT;

// ---- names
// A part of a path between two '/'. On the host also: every system must store it under exactly this name, and Windows
// would drop a dot or space at its end.
static int part_ok(const char *s, size_t n, int host) {
    if (!n || (s[0] == '.' && (n == 1 || (n == 2 && s[1] == '.')))) return 0;
    if (host && (s[n - 1] == '.' || s[n - 1] == ' ')) return 0;
    for (size_t i = 0; i < n; i++)
        if (s[i] == '\\' || (host && ((unsigned char)s[i] < ' ' || strchr(":*?\"<>|", s[i])))) return 0;
    return 1;
}

static int parts_ok(const char *s, size_t n, int host) {
    for (const char *end = s + n;;) {
        const char *slash = memchr(s, '/', (size_t)(end - s));
        if (!part_ok(s, (size_t)((slash ? slash : end) - s), host)) return 0;
        if (!slash) return 1;
        s = slash + 1;
    }
}

int fs_path_ok(const char *path) { return path && parts_ok(path, strlen(path), 0); }

// ---- mounts
static int find(const char *name, size_t n) {   // under the lock
    for (int i = 0; i < FS_MOUNTS; i++)
        if (mounts[i].kind && !strncmp(mounts[i].name, name, n) && !mounts[i].name[n]) return i;
    return -1;
}

uint32_t fs_mount_add(const char *name, int kind, const char *folder, uint32_t invalid) {
    size_t n = name ? strlen(name) : 0;
    if (!n || n >= FS_NAME || strpbrk(name, ":/") || (kind == FS_ROM && !fs_path_ok(name))) return invalid;
    if (folder && strlen(folder) >= FS_PATH) rt_fatal("fs: the folder of mount %s has too long a path: %s", name, folder);
    plat_mutex_lock(&lock);
    int i = find(name, n), there = i >= 0 ? mounts[i].kind : FS_NONE;
    for (i = 0; !there && i < FS_MOUNTS && mounts[i].kind;) i++;
    if (!there && i < FS_MOUNTS) {
        mounts[i].kind = kind;
        strcpy(mounts[i].name, name), strcpy(mounts[i].folder, folder ? folder : "");
        if (kind == FS_ROM && game_rom < 0) game_rom = i;
    }
    plat_mutex_unlock(&lock);
    if (there) return there == FS_ROM && kind == FS_ROM ? 0 : FS_R_ALREADY_EXISTS;
    if (i == FS_MOUNTS) rt_fatal("fs: more than %d mounts: %s", FS_MOUNTS, name);
    rt_log("fs mount %s: -> %s", name, folder ? folder : "RomFS");
    return 0;
}

int fs_mount_remove(const char *name) {
    plat_mutex_lock(&lock);
    int i = name ? find(name, strlen(name)) : -1, kind = i < 0 ? FS_NONE : mounts[i].kind, stays = i >= 0 && i == game_rom;
    if (kind && !stays) mounts[i].kind = FS_NONE;
    plat_mutex_unlock(&lock);
    if (kind) rt_log("fs unmount %s%s", name, stays ? ": kept, the game's RomFS" : "");
    return kind;
}

int fs_mount_kind(const char *name, size_t length) {
    plat_mutex_lock_shared(&lock);
    int i = length ? find(name, length) : -1, kind = i < 0 ? FS_NONE : mounts[i].kind;
    plat_mutex_unlock_shared(&lock);
    return kind;
}

// ---- paths
static void place(const char *path, FsPlace *out) {
    out->kind = FS_NONE, out->error = FS_R_INVALID_PATH, out->mount = -1, out->slash = 0;
    out->name = out->path, *out->path = 0;
    const char *colon = path ? strchr(path, ':') : NULL, *rest = colon ? colon + 1 : NULL;
    if (!colon) return;
    size_t base = 0;
    plat_mutex_lock_shared(&lock);
    int i = colon > path ? find(path, (size_t)(colon - path)) : -1;
    if (i >= 0) {
        out->kind = mounts[i].kind, out->mount = i;
        base = strlen(mounts[i].folder);
        memcpy(out->path, mounts[i].folder, base + 1);
    }
    plat_mutex_unlock_shared(&lock);
    int rom = out->kind == FS_ROM;
    if (rom) out->error = FS_R_PATH_NOT_FOUND;   // whatever is wrong with the path
    if (*rest != '/') return;
    if (i < 0) {
        out->error = FS_R_PATH_NOT_FOUND;
        return;
    }
    // The game joins "content:/" and names that start with '/', and asks for RomFS folders with any number of '/' at the end
    do rest++; while (rom && *rest == '/');
    size_t n = strlen(rest);
    while (n && rest[n - 1] == '/') {
        n--, out->slash = 1;
        if (!rom) break;
    }
    if ((n || out->slash) && !parts_ok(rest, n, !rom)) return;
    size_t at = base + (n && !rom);
    if (at + n >= FS_PATH) return;
    if (at > base) out->path[base] = '/';
    out->path[at + n] = 0, memcpy(out->path + at, rest, n);
    out->name = out->path + at;
    out->error = 0;
}

void fs_place(const char *path, FsPlace *out) {
    place(path, out);
    if (out->error) *out->path = 0, out->name = out->path;   // not the mount's folder, for a call that would forget to look
}
