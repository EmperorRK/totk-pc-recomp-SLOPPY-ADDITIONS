// The nn::fs calls of the game and of mod plugins, answered on the host: the RomFS by romfs.c, everything else from
// folders of the profile (rt_config()->profile):
//
//   save, save-tx, save-backup   the save, its working copy and commits, its backups (save_live.h)
//   temp                         emptied at every start
//   cache/<index>                cache storage
//   sdcard                       the SD card a plugin mounts, under a name of its choice (Zonai Fieldworks keeps its
//                                settings and logs there); the game never mounts it
//
// As on the console, changes to the save become the save at Commit, all or none, and are lost without one.
// The results are the ones the sdk's own code gives (read in Ghidra), or its RomFS for a path there.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dirtree.h"
#include "fs.h"
#include "fs_mount.h"
#include "fs_table.h"
#include "host.h"
#include "platform/platform.h"
#include "save_live.h"
#include "vk_pad_photo.h"

#define TOTK_APPLICATION_ID 0x0100f2c0115b6000ull
#define FILE_BASE 0x200000000ull
#define DIR_BASE 0x300000000ull
enum { NFILES = 1024, NDIRS = 256, IO_PART = 1 << 30 };   // IO_PART: the most one read or write of the host takes

typedef struct { PlatFile *file; int mode, save; } File;   // save: a file of the working copy, open for writing
typedef struct { TreeList in; int mode, next; PlatMutex turn; } Dir;   // in: what the folder held at the open
FS_TABLE(files, File, NFILES);
FS_TABLE(dirs, Dir, NDIRS);

// ---- the profile
static char profile[1024];
static volatile int32_t storage_ready;

static const char *in_profile(char out[FS_PATH], const char *name) {
    snprintf(out, FS_PATH, "%s/%s", profile, name);
    return out;
}

static const char *need_folder(const char *path) {
    if (tree_make(path)) rt_fatal("fs: cannot create directory %s", path);
    return path;
}

static void set_profile(const char *folder) {
    if (!folder || snprintf(profile, sizeof profile, "%s", folder) >= (int)sizeof profile) rt_fatal("fs: the profile's path is missing or too long");
}

void fs_host_set_profile(const char *dir) {
    if (plat_cas32(&storage_ready, 0, 0)) rt_fatal("fs_host_set_profile after the first storage use");
    set_profile(dir);
}

static void storage_init(void *unused) {
    (void)unused;
    uint64_t uid[2];
    char user[33], path[FS_PATH];
    if (!*profile) set_profile(rt_config()->profile);
    account_uid(uid);
    snprintf(user, sizeof user, "%016llx%016llx", (unsigned long long)uid[1], (unsigned long long)uid[0]);
    save_live_open(profile, user);
    tree_delete(in_profile(path, "temp"), 0, NULL);
    need_folder(path);
    need_folder(in_profile(path, "cache"));
    plat_xchg32(&storage_ready, 1);
    rt_log("host save storage: %s", save_live_committed());
}

static void storage(void) {
    static PlatOnce once = PLAT_ONCE_INIT;
    plat_once(&once, storage_init, NULL);
}

static uint32_t result_of(int error) {
    switch (error) {
    case PLAT_FS_OK: return 0;
    case PLAT_FS_NOT_FOUND: return FS_R_PATH_NOT_FOUND;
    case PLAT_FS_EXISTS: return FS_R_ALREADY_EXISTS;
    case PLAT_FS_NOT_EMPTY: return FS_R_NOT_EMPTY;
    default: return FS_R_INVALID_ARGUMENT;
    }
}

// ---- mounts
static uint32_t mount_rom(const char *name) {
    fs_init();
    return fs_mount_add(name, FS_ROM, NULL, FS_R_INVALID);
}

static uint32_t mount(const char *name, int kind, const char *folder) { return fs_mount_add(name, kind, folder, FS_R_INVALID_ARGUMENT); }

static int is_player(const uint64_t *uid) {
    uint64_t me[2];
    account_uid(me);
    return uid && uid[0] == me[0] && uid[1] == me[1];
}

static int save_exists(uint64_t application, const uint64_t *uid) {   // no other title has a save here (data-link bonuses)
    storage();
    return application == TOTK_APPLICATION_ID && is_player(uid);
}

static uint32_t save_exists_out(uint8_t *out, const uint64_t *uid) {
    if (!out) return FS_R_NULLPTR;
    *out = (uint8_t)save_exists(TOTK_APPLICATION_ID, uid);
    return 0;
}

static uint32_t mount_save(const char *name, const uint64_t *uid) {
    if (!save_exists(TOTK_APPLICATION_ID, uid)) return FS_R_TARGET_NOT_FOUND;
    uint32_t r = mount(name, FS_SAVE, save_live_mount());
    if (r) save_live_unmount();
    return r;
}

static uint32_t mount_save_ro(const char *name, uint64_t application, const uint64_t *uid) {
    return save_exists(application, uid) ? mount(name, FS_SAVE_RO, save_live_committed()) : FS_R_TARGET_NOT_FOUND;
}

static uint32_t mount_temp(const char *name) {
    char path[FS_PATH];
    storage();
    return mount(name, FS_TEMP, in_profile(path, "temp"));
}

static uint32_t mount_sdcard(const char *name) {
    char path[FS_PATH];
    storage();
    return mount(name, FS_SDCARD, need_folder(in_profile(path, "sdcard")));
}

static void unmount(const char *name) {
    int kind = fs_mount_remove(name);
    if (!kind) rt_fatal("fs: unmount of unknown mount %s", name ? name : "(null)");
    if (kind == FS_SAVE) save_live_unmount();
}

static int is_mounted(const char *name) { return name && fs_mount_kind(name, strlen(name)); }

static int is_path_mounted(const char *path) {   // "@Host" paths have a ':' too, but no mount
    const char *colon = path && strncmp(path, "@Host", 5) ? strchr(path, ':') : NULL;
    return colon && fs_mount_kind(path, (size_t)(colon - path));
}

// ---- cache storage
static const char *cache_path(char out[FS_PATH], int index) {
    storage();
    snprintf(out, FS_PATH, "%s/cache/%d", profile, index);
    return out;
}

static uint32_t create_cache(int index, int64_t size, int64_t journal) {
    char path[FS_PATH];
    cache_path(path, index);
    return index < 0 || size < 0 || journal < 0 ? FS_R_INVALID_ARGUMENT : result_of(plat_fs_mkdir(path));
}

static uint32_t delete_cache(int index) {
    char path[FS_PATH];
    return tree_delete(cache_path(path, index), 0, NULL) ? FS_R_TARGET_NOT_FOUND : 0;
}

static uint32_t mount_cache(const char *name, int index) {
    char path[FS_PATH];
    return plat_fs_kind(cache_path(path, index)) == PLAT_FS_DIR ? mount(name, FS_CACHE, path) : FS_R_TARGET_NOT_FOUND;
}

typedef struct { int32_t index; uint8_t reserved[0x1c]; } CacheStorageInfo;
_Static_assert(sizeof(CacheStorageInfo) == 0x20, "nn::fs::CacheStorageInfo");
typedef struct { TreeList in; int next; } CacheList;   // the guest's handle is its address

static uint32_t open_cache_list(uint64_t *out) {
    char path[FS_PATH];
    storage();
    if (!out) return FS_R_INVALID_ARGUMENT;
    CacheList *l = calloc(1, sizeof *l);
    if (!l) rt_fatal("fs: out of memory for the list of cache storages");
    tree_list(in_profile(path, "cache"), &l->in);
    *out = (uint64_t)(uintptr_t)l;
    return 0;
}

static uint32_t read_cache_list(int32_t *count, CacheStorageInfo *out, uint64_t handle, int max) {
    CacheList *l = (CacheList *)(uintptr_t)handle;
    if (!l || !count || max < 0 || (!out && max)) return FS_R_INVALID_ARGUMENT;
    for (*count = 0; *count < max && l->next < l->in.count;) {
        const TreeEntry *e = &l->in.entry[l->next++];
        size_t digits = strspn(e->name, "0123456789");
        if (e->kind == PLAT_FS_DIR && digits && digits < 10 && !e->name[digits]) out[(*count)++] = (CacheStorageInfo){.index = atoi(e->name)};
    }
    return 0;
}

static void close_cache_list(uint64_t handle) {
    CacheList *l = (CacheList *)(uintptr_t)handle;
    if (l) tree_list_free(&l->in);
    free(l);
}

// ---- paths
// The place of something a call will change. A change to the save takes part in it until `save` goes out of its block.
static uint32_t to_change(const char *path, FsPlace *at, SaveChange *save) {
    fs_place(path, at);
    if (at->kind == FS_ROM) return FS_R_ROMFS_WRITE;
    if (at->error) return at->error;
    if (at->kind == FS_SAVE_RO) return FS_R_UNSUPPORTED_OPEN;
    if (at->kind == FS_SAVE) save_live_change(save);
    return 0;
}

// The same for a folder that will go: it is there, and not a mount's root.
static uint32_t folder_to_change(const char *path, FsPlace *at, SaveChange *save) {
    uint32_t r = to_change(path, at, save);
    return r ? r : !*at->name ? FS_R_INVALID_PATH : plat_fs_kind(at->path) != PLAT_FS_DIR ? FS_R_PATH_NOT_FOUND : 0;
}

// The type of what stands at a place, or -1.
static int type_at(const FsPlace *at) {
    if (at->kind == FS_ROM) {
        int type = romfs_type(at->name);
        return at->slash && type == FS_ENTRY_FILE ? -1 : type;
    }
    int kind = plat_fs_kind(at->path);
    return kind == PLAT_FS_MISSING ? -1 : kind == PLAT_FS_DIR ? FS_ENTRY_DIRECTORY : FS_ENTRY_FILE;
}

static uint32_t entry_type(int32_t *out, const char *path) {
    FsPlace at;
    fs_place(path, &at);
    if (at.kind == FS_ROM && !out) return FS_R_INVALID;
    if (at.error) return at.error;
    if (!out) return FS_R_INVALID_ARGUMENT;
    int type = type_at(&at);
    if (type >= 0) *out = type;
    return type < 0 ? FS_R_PATH_NOT_FOUND : 0;
}

// ---- open files
static const File *file_use(uint64_t h) { return h >= FILE_BASE ? fs_table_use(&files, h - FILE_BASE) : NULL; }
static uint32_t file_done(uint64_t h, uint32_t result) { return fs_table_done(&files, h - FILE_BASE), result; }

// Quick load (quicksave.c): while a folder is set, the game's reads of save:/slot_<n>/<file> get <file> of that folder,
// whatever slot it loads, and no slot is written for it. A file missing there is missing: one of the slot's own would
// mix two saves.
static char quick_folder[FS_PATH];
static volatile int32_t quick_on, quick_opens;

void fs_save_read_from(const char *dir) {
    if (dir) {
        if (snprintf(quick_folder, sizeof quick_folder, "%s", dir) >= (int)sizeof quick_folder) *quick_folder = 0;
        plat_xchg32(&quick_opens, 0);
    }
    plat_xchg32(&quick_on, dir != NULL);
}

int fs_save_read_from_hits(void) { return plat_cas32(&quick_opens, 0, 0); }

static const char *file_of_slot(const char *name) {   // "<file>" of "slot_<n>/<file>", else NULL
    if (strncmp(name, "slot_", 5)) return NULL;
    size_t n = strspn(name += 5, "0123456789");
    const char *file = name + n + 1;
    return n && name[n] == '/' && *file && !strchr(file, '/') ? file : NULL;
}

static uint32_t open_file(uint64_t *out, const char *path, int mode) {
    FsPlace at;
    fs_place(path, &at);
    int writes = mode & FS_OPEN_WRITE;
    fs_trace(at.kind == FS_ROM ? "rom" : writes ? "write" : "read", path);
    if (at.kind == FS_ROM) {
        if (!out || mode != FS_OPEN_READ) return FS_R_UNSUPPORTED_OPEN;
        return at.error || at.slash ? FS_R_PATH_NOT_FOUND : romfs_open(out, at.name);
    }
    if (!out || !(mode & (FS_OPEN_READ | FS_OPEN_WRITE)) || mode & ~(FS_OPEN_READ | FS_OPEN_WRITE | FS_OPEN_APPEND)) return FS_R_INVALID_ARGUMENT;
    if (at.error) return at.error;
    int save = at.kind == FS_SAVE, error = 0;
    const char *file = file_of_slot(at.name), *open = at.path;
    char quick[FS_PATH];
    if (save && !writes && file && plat_cas32(&quick_on, 0, 0)) {
        if (!*quick_folder || snprintf(quick, sizeof quick, "%s/%s", quick_folder, file) >= (int)sizeof quick) return FS_R_PATH_NOT_FOUND;
        open = quick;
    }
    if (plat_fs_kind(open) != PLAT_FS_FILE) return FS_R_PATH_NOT_FOUND;
    if (at.kind == FS_SAVE_RO && writes) return FS_R_UNSUPPORTED_OPEN;
    const char *leaf = strrchr(at.name, '/');
    if ((save || at.kind == FS_SAVE_RO) && !writes && leaf && !strcmp(leaf, "/progress.sav")) save_live_read();
    File f = {plat_fs_open(open, writes != 0, &error), mode, save && writes};
    if (!f.file) return result_of(error);
    int64_t slot = fs_table_add(&files, &f);
    if (slot < 0) rt_fatal("fs: more than %d host files are open", NFILES);
    *out = FILE_BASE + (uint64_t)slot;
    if (open == quick) {
        rt_log("fs: quick load: %s read from %s", path, quick);
        plat_inc32(&quick_opens);
    }
    if (f.save) {
        SaveChange change SAVE_CHANGE = {0};
        save_live_change(&change);
        save_live_writing(1);
        vk_pad_photo_kept(path);
    }
    return 0;
}

static void close_file(uint64_t h) {
    File f;
    if (romfs_handle(h)) {
        romfs_close(h);
        return;
    }
    if (h < FILE_BASE || !fs_table_remove(&files, h - FILE_BASE, &f)) rt_fatal("fs: close of invalid file handle %#llx", (unsigned long long)h);
    SaveChange change SAVE_CHANGE = {0};
    if (f.save) save_live_change(&change), save_live_writing(-1);
    plat_file_close(f.file);
}

static uint32_t read_file(uint64_t *out, uint64_t h, int64_t offset, void *buffer, uint64_t size) {
    if (romfs_handle(h)) return romfs_read(out, h, offset, buffer, size);
    const File *f = !out || offset < 0 || (!buffer && size) ? NULL : file_use(h);
    if (!f) return FS_R_INVALID_ARGUMENT;
    if (!(f->mode & FS_OPEN_READ)) return file_done(h, FS_R_OPEN_MODE);
    mem_thaw((uintptr_t)buffer, size);   // the system refuses to write to a frozen page, where the game's own write is caught
    uint64_t done = 0;
    for (int64_t n = 1; n && done < size; done += (uint64_t)n) {
        n = plat_file_pread(f->file, (char *)buffer + done, (uint32_t)(size - done < IO_PART ? size - done : IO_PART), (uint64_t)offset + done);
        if (n < 0) rt_fatal("fs: host save read failure (%s)", n == -2 ? "the buffer is not writable" : "the file cannot be read");
    }
    *out = done;
    return file_done(h, 0);
}

static uint32_t read_exact(uint64_t h, int64_t offset, void *buffer, uint64_t size) {   // the overload that tells no size
    uint64_t n = 0;
    uint32_t r = read_file(&n, h, offset, buffer, size);
    return r ? r : n < size ? FS_R_OUT_OF_RANGE : 0;
}

static uint32_t write_file(uint64_t h, int64_t offset, const void *buffer, uint64_t size, const int32_t *option) {
    const File *f = offset < 0 || (!buffer && size) ? NULL : file_use(h);
    if (!f) return FS_R_INVALID_ARGUMENT;
    if (!(f->mode & FS_OPEN_WRITE)) return file_done(h, FS_R_OPEN_MODE);
    PlatFileId id;
    if (!plat_file_id(f->file, &id)) rt_fatal("fs: the size of a host file is not known");
    if (!(f->mode & FS_OPEN_APPEND) && (uint64_t)offset + size > id.size) return file_done(h, FS_R_APPEND_REQUIRED);
    SaveChange change SAVE_CHANGE = {0};
    if (f->save) save_live_change(&change);
    mem_heap_commit((uintptr_t)buffer, size);   // TOTK_HEAP_LAZY: the system reads the buffer, so its memory must exist
    int64_t n;
    for (uint64_t done = 0; done < size; done += (uint64_t)n) {
        n = plat_file_pwrite(f->file, (const char *)buffer + done, (uint32_t)(size - done < IO_PART ? size - done : IO_PART), (uint64_t)offset + done);
        if (n <= 0) rt_fatal("fs: host save write failure");
    }
    int flush = option && *option & 1;   // nn::fs::WriteOptionFlag_Flush
    return file_done(h, flush && !plat_file_fsync(f->file) ? FS_R_INVALID_ARGUMENT : 0);
}

static uint32_t file_size(int64_t *out, uint64_t h) {
    if (romfs_handle(h)) return romfs_size(out, h);
    const File *f = out ? file_use(h) : NULL;
    if (!f) return FS_R_INVALID_ARGUMENT;
    PlatFileId id;
    int ok = plat_file_id(f->file, &id);
    if (ok) *out = (int64_t)id.size;
    return file_done(h, ok ? 0 : FS_R_INVALID_ARGUMENT);
}

static uint32_t set_file_size(uint64_t h, int64_t size) {
    const File *f = size < 0 ? NULL : file_use(h);
    if (!f) return FS_R_INVALID_ARGUMENT;
    if (!(f->mode & FS_OPEN_WRITE)) return file_done(h, FS_R_OPEN_MODE);
    SaveChange change SAVE_CHANGE = {0};
    if (f->save) save_live_change(&change);
    return file_done(h, result_of(plat_file_set_size(f->file, (uint64_t)size)));
}

static uint32_t flush_file(uint64_t h) {
    const File *f = file_use(h);
    if (!f) return FS_R_INVALID_ARGUMENT;
    return file_done(h, f->mode & FS_OPEN_WRITE && !plat_file_fsync(f->file) ? FS_R_INVALID_ARGUMENT : 0);
}

static int open_mode(uint64_t h) {
    if (romfs_handle(h)) return FS_OPEN_READ;
    const File *f = file_use(h);
    return f ? (int)file_done(h, (uint32_t)f->mode) : 0;
}

// What the save's working copy holds becomes the save, on a thread of its own: a failure there is logged, and the next
// Commit makes up for it. The other mounts have no such step, so what was written has to reach the disk.
static uint32_t commit(const char *name) {
    int kind = name ? fs_mount_kind(name, strlen(name)) : FS_NONE;
    if (kind == FS_NONE || kind == FS_ROM) return FS_R_PATH_NOT_FOUND;
    if (kind == FS_SAVE) return save_live_commit(), 0;
    uint32_t result = 0;
    for (uint64_t h = FILE_BASE; h < FILE_BASE + NFILES; h++) {
        const File *f = file_use(h);
        if (!f) continue;
        if (f->mode & FS_OPEN_WRITE && !plat_file_fsync(f->file)) result = FS_R_INVALID_ARGUMENT;
        file_done(h, 0);
    }
    return result;
}

// ---- files and folders by their path
static uint32_t create_file(const char *path, int64_t size) {
    FsPlace at;
    SaveChange change SAVE_CHANGE = {0};
    uint32_t r = to_change(path, &at, &change);
    if (r) return r;
    if (size < 0) return FS_R_INVALID_ARGUMENT;
    int error = 0;
    PlatFile *f = plat_fs_create(at.path, &error);
    if (!f) return result_of(error);
    if (size) error = plat_file_set_size(f, (uint64_t)size);
    plat_file_close(f);
    return result_of(error);
}

static uint32_t delete_file(const char *path) {
    FsPlace at;
    SaveChange change SAVE_CHANGE = {0};
    uint32_t r = to_change(path, &at, &change);
    return r ? r : plat_fs_kind(at.path) == PLAT_FS_DIR ? FS_R_INVALID_ARGUMENT : result_of(plat_fs_unlink(at.path));
}

static uint32_t create_directory(const char *path) {
    FsPlace at;
    SaveChange change SAVE_CHANGE = {0};
    uint32_t r = to_change(path, &at, &change);
    return r ? r : result_of(plat_fs_mkdir(at.path));
}

static uint32_t delete_directory(const char *path) {   // an empty one
    FsPlace at;
    SaveChange change SAVE_CHANGE = {0};
    uint32_t r = folder_to_change(path, &at, &change);
    return r ? r : result_of(plat_fs_rmdir(at.path));
}

static uint32_t delete_recursive(const char *path) {
    FsPlace at;
    SaveChange change SAVE_CHANGE = {0};
    uint32_t r = folder_to_change(path, &at, &change);
    return r ? r : tree_delete(at.path, 0, NULL) ? FS_R_INVALID_ARGUMENT : 0;
}

static uint32_t clean_recursive(const char *path) {   // what is in it goes; it may be a mount's root
    FsPlace at;
    TreeList in;
    SaveChange change SAVE_CHANGE = {0};
    uint32_t r = to_change(path, &at, &change);
    if (r) return r;
    if (plat_fs_kind(at.path) != PLAT_FS_DIR) return FS_R_PATH_NOT_FOUND;
    int error = tree_list(at.path, &in), stays = 0;
    for (int i = 0; i < in.count; i++) {
        char *path_in = tree_join(at.path, in.entry[i].name);
        stays |= tree_delete(path_in, 0, NULL);
        free(path_in);
    }
    tree_list_free(&in);
    return error ? result_of(error) : stays ? FS_R_INVALID_ARGUMENT : 0;
}

static uint32_t rename_entry(const char *from, const char *to, int folder) {
    FsPlace a, b;
    SaveChange change SAVE_CHANGE = {0};
    fs_place(to, &b);
    uint32_t r = folder ? folder_to_change(from, &a, &change) : to_change(from, &a, &change);
    if ((a.kind == FS_ROM) != (b.kind == FS_ROM)) return FS_R_INVALID_PATH;   // from one mount to another
    if (r || b.error) return r ? r : b.error;
    if (a.mount != b.mount || (folder && !*b.name)) return FS_R_INVALID_PATH;
    if (tree_exists(b.path)) return FS_R_ALREADY_EXISTS;
    size_t n = strlen(a.path);
    if (folder && !strncmp(a.path, b.path, n) && b.path[n] == '/') return FS_R_INVALID_PATH;   // into itself
    return result_of(plat_fs_rename(a.path, b.path, 0));
}

static uint32_t read_file_at_once(const char *path, void *buffer, uint64_t size) {   // the file must have this size
    uint64_t h = 0;
    int64_t has = 0;
    uint32_t r = open_file(&h, path, FS_OPEN_READ);
    if (r) return r;
    r = file_size(&has, h);
    if (!r) r = (uint64_t)has == size ? read_exact(h, 0, buffer, size) : FS_R_INVALID_SIZE;
    close_file(h);
    return r;
}

static uint32_t create_and_write_file_at_once(const char *path, const void *buffer, uint64_t size) {
    uint64_t h = 0;
    uint32_t r = create_file(path, (int64_t)size);
    if (!r) r = open_file(&h, path, FS_OPEN_WRITE);
    if (r) return r;
    r = write_file(h, 0, buffer, size, &(int32_t){1});
    close_file(h);
    return r;
}

// ---- open folders
typedef struct { char name[769]; uint8_t pad0[3]; int8_t type; uint8_t pad1[3]; int64_t size; } DirectoryEntry;
_Static_assert(sizeof(DirectoryEntry) == 0x310, "nn::fs::DirectoryEntry");

static Dir *dir_use(uint64_t h) { return h >= DIR_BASE ? fs_table_use(&dirs, h - DIR_BASE) : NULL; }
static uint32_t dir_done(uint64_t h, uint32_t result) { return fs_table_done(&dirs, h - DIR_BASE), result; }

// Whether a listing opened for these kinds has the entry; a name too long for DirectoryEntry is left out.
static int is_listed(const TreeEntry *e, int mode) {
    return mode & (e->kind == PLAT_FS_DIR ? FS_DIR_DIRECTORIES : FS_DIR_FILES) && strlen(e->name) < sizeof((DirectoryEntry *)0)->name;
}

static uint32_t open_directory(uint64_t *out, const char *path, int mode) {
    FsPlace at;
    Dir d = {.mode = mode, .turn = PLAT_MUTEX_INIT};
    fs_trace("dir", path);
    if (!out) return FS_R_NULLPTR;
    fs_place(path, &at);
    int rom = at.kind == FS_ROM;
    if (at.error && !rom) return at.error;
    if (!(mode & (FS_DIR_DIRECTORIES | FS_DIR_FILES)) || mode & ~(FS_DIR_DIRECTORIES | FS_DIR_FILES | FS_DIR_NO_FILE_SIZE)) return FS_R_DIR_OPEN_MODE;
    if (at.error || type_at(&at) != FS_ENTRY_DIRECTORY) return FS_R_PATH_NOT_FOUND;   // a file too, as on the console
    int error = !rom ? tree_list(at.path, &d.in) : romfs_list(at.name, tree_list_add, &d.in) ? 0 : PLAT_FS_NOT_FOUND;
    int64_t slot = error ? -1 : fs_table_add(&dirs, &d);
    if (error) {
        tree_list_free(&d.in);
        return result_of(error);
    }
    if (slot < 0) rt_fatal("fs: more than %d folders are open", NDIRS);
    *out = DIR_BASE + (uint64_t)slot;
    return 0;
}

static uint32_t read_directory(int64_t *count, DirectoryEntry *out, uint64_t h, int64_t max) {
    Dir *d = dir_use(h);
    if (!d) return FS_R_INVALID_ARGUMENT;
    if (!count || (!out && max)) return dir_done(h, FS_R_NULLPTR);
    if (max < 0) return dir_done(h, FS_R_INVALID_ARGUMENT);
    int64_t n = 0;
    plat_mutex_lock(&d->turn);
    for (; n < max && d->next < d->in.count; d->next++) {
        const TreeEntry *e = &d->in.entry[d->next];
        if (!is_listed(e, d->mode)) continue;
        int folder = e->kind == PLAT_FS_DIR;
        out[n] = (DirectoryEntry){.type = folder ? FS_ENTRY_DIRECTORY : FS_ENTRY_FILE, .size = folder ? 0 : (int64_t)e->size};
        strcpy(out[n++].name, e->name);
    }
    plat_mutex_unlock(&d->turn);
    *count = n;
    return dir_done(h, 0);
}

static uint32_t entry_count(int64_t *out, uint64_t h) {   // of the whole folder, however far it was read
    const Dir *d = dir_use(h);
    if (!d) return FS_R_INVALID_ARGUMENT;
    if (!out) return dir_done(h, FS_R_NULLPTR);
    int64_t n = 0;
    for (int i = 0; i < d->in.count; i++) n += is_listed(&d->in.entry[i], d->mode);
    *out = n;
    return dir_done(h, 0);
}

static void close_directory(uint64_t h) {
    Dir d;
    if (h < DIR_BASE || !fs_table_remove(&dirs, h - DIR_BASE, &d)) rt_fatal("fs: close of invalid directory handle %#llx", (unsigned long long)h);
    tree_list_free(&d.in);
}

// ---- what a file or a volume is like
// nn::fs::QueryRangeInfo is all 0 for a range that is neither encrypted nor slowed down on purpose, and none is here.
static uint32_t query_range(void *info, uint64_t h, int64_t offset) {
    int64_t size = 0;
    if (file_size(&size, h)) return FS_R_INVALID_ARGUMENT;
    if (!info) return FS_R_NULLPTR;
    if (offset < 0 || offset > size) return offset < 0 ? FS_R_INVALID_OFFSET : FS_R_OUT_OF_RANGE;
    memset(info, 0, 0x40);
    return 0;
}

// nn::fs::FileTimeStampRaw: three times in seconds since 1970, then whether they are local times. The sdk does not say
// which is which, so all are the time of the last write. FileTimeStamp is the same without what pads it.
typedef struct { int64_t time[3]; uint8_t local, pad[7]; } FileTimeStampRaw;
_Static_assert(sizeof(FileTimeStampRaw) == 0x20, "nn::fs::FileTimeStampRaw");
enum { TIME_STAMP = 0x19 };

static uint32_t time_stamp(void *out, const char *path, size_t size) {
    FsPlace at;
    int64_t t = 0;
    fs_place(path, &at);
    if (!out) return FS_R_NULLPTR;
    if (at.kind == FS_ROM) return FS_R_NOT_IMPLEMENTED;
    if (at.error) return at.error;
    if (type_at(&at) < 0 || !plat_fs_mtime(at.path, &t)) return FS_R_PATH_NOT_FOUND;
    memcpy(out, &(FileTimeStampRaw){.time = {t, t, t}}, size);
    return 0;
}

static uint32_t space(int64_t *out, const FsPlace *at, int total) {
    uint64_t free_bytes, all;
    if (!plat_fs_space(at->path, &free_bytes, &all)) return FS_R_INVALID_ARGUMENT;
    *out = (int64_t)(total ? all : free_bytes);
    return 0;
}

static uint32_t free_space(int64_t *out, const char *name) {   // "save" or "save:/", no path below it
    char root[FS_NAME + 2];
    FsPlace at;
    if (!out || !name) return FS_R_NULLPTR;
    size_t n = strcspn(name, ":"), slashes = name[n] ? strspn(name + n + 1, "/") : 0;
    if (!n || n >= FS_NAME || (name[n] && name[n + 1 + slashes])) return FS_R_INVALID_MOUNT_NAME;
    snprintf(root, sizeof root, "%.*s:/", (int)n, name);
    fs_place(root, &at);
    if (at.kind == FS_ROM) return *out = 0, 0;
    return at.error ? at.error : space(out, &at, 0);
}

static uint32_t total_space(int64_t *out, const char *path) {
    FsPlace at;
    fs_place(path, &at);
    if (!out) return FS_R_NULLPTR;
    if (at.kind == FS_ROM) return FS_R_ROMFS_TOTAL_SPACE;
    return at.error ? at.error : type_at(&at) < 0 ? FS_R_PATH_NOT_FOUND : space(out, &at, 1);
}

// ---- the calls
// A Uid and the options of a read or write come by reference; handles, an ApplicationId and the rest in a register.
#define P(i) arg_p(c, i)
#define X(i) arg_x(c, i)
#define I32(i) ((int32_t)arg_x(c, i))
#define I64(i) ((int64_t)arg_x(c, i))
#define FN RT_CAT(fs_call_, __LINE__)
// One line per function of the sdk. CALL: with what it does. PATH, OPEN, HANDLE: with its result; one that failed is
// noted under `name` with the path or the handle in argument `arg`, by OPEN as an open too.
#define CALL(symbol, body) \
    static void FN(Cpu *c) { body; } \
    HOST_OVERRIDE("_ZN2nn2fs" symbol, FN);
#define PATH_AS(symbol, name, arg, result, open) \
    CALL(symbol, uint32_t r = result; if (r) fs_failed(c, name, P(arg), r, open); ret_x(c, r))
#define PATH(symbol, name, arg, result) PATH_AS(symbol, name, arg, result, 0)
#define OPEN(symbol, name, arg, result) PATH_AS(symbol, name, arg, result, 1)
#define HANDLE(symbol, name, arg, result) \
    CALL(symbol, uint32_t r = result; if (r) fs_failed_handle(c, name, X(arg), r); ret_x(c, r))

CALL("24InitializeForApplicationEv", (void)c; fs_init())
CALL("26SetPriorityOnCurrentThreadENS0_8PriorityE", (void)c)   // the order of requests inside the console's file service
// mounts
PATH("8MountRomEPKcPvm", "MountRom", 0, mount_rom(P(0)))
PATH("8MountRomEPKc", "MountRom", 0, mount_rom(P(0)))
CALL("22QueryMountRomCacheSizeEPm", uint64_t *size = P(0); if (size) *size = 0; ret_x(c, size ? 0 : FS_R_INVALID))   // needs none
PATH("13MountSaveDataEPKcRKNS_7account3UidE", "MountSaveData", 0, mount_save(P(0), P(1)))
PATH("21MountSaveDataReadOnlyEPKcNS_13ApplicationIdERKNS_7account3UidE", "MountSaveDataReadOnly", 0, mount_save_ro(P(0), X(1), P(2)))
PATH("21MountTemporaryStorageEPKc", "MountTemporaryStorage", 0, mount_temp(P(0)))
PATH("11MountSdCardEPKc", "MountSdCard", 0, mount_sdcard(P(0)))
PATH("17MountCacheStorageEPKci", "MountCacheStorage", 0, mount_cache(P(0), I32(1)))
PATH("17MountCacheStorageEPKc", "MountCacheStorage", 0, mount_cache(P(0), 0))
CALL("7UnmountEPKc", unmount(P(0)))
CALL("9IsMountedEPKc", ret_x(c, (uint64_t)is_mounted(P(0))))
CALL("13IsPathMountedEPKc", ret_x(c, (uint64_t)is_path_mounted(P(0))))
PATH("6CommitEPKc", "Commit", 0, commit(P(0)))
PATH("14CommitSaveDataEPKc", "CommitSaveData", 0, commit(P(0)))
CALL("18IsSaveDataExistingENS_13ApplicationIdERKNS_7account3UidE", ret_x(c, (uint64_t)save_exists(X(0), P(1))))
CALL("18IsSaveDataExistingERKNS_7account3UidE", ret_x(c, (uint64_t)save_exists(TOTK_APPLICATION_ID, P(0))))
CALL("18IsSaveDataExistingEPbRKNS_7account3UidE", ret_x(c, save_exists_out(P(0), P(1))))
CALL("18CreateCacheStorageEill", ret_x(c, create_cache(I32(0), I64(1), I64(2))))
CALL("18DeleteCacheStorageEi", ret_x(c, delete_cache(I32(0))))
CALL("20OpenCacheStorageListEPNS0_22CacheStorageListHandleE", ret_x(c, open_cache_list(P(0))))
CALL("20ReadCacheStorageListEPiPNS0_16CacheStorageInfoENS0_22CacheStorageListHandleEi", ret_x(c, read_cache_list(P(0), P(1), X(2), I32(3))))
CALL("21CloseCacheStorageListENS0_22CacheStorageListHandleE", close_cache_list(X(0)))
// open files
OPEN("8OpenFileEPNS0_10FileHandleEPKci", "OpenFile", 1, open_file(P(0), P(1), I32(2)))
CALL("9CloseFileENS0_10FileHandleE", close_file(X(0)))
HANDLE("8ReadFileEPmNS0_10FileHandleElPvm", "ReadFile", 1, read_file(P(0), X(1), I64(2), P(3), X(4)))
HANDLE("8ReadFileEPmNS0_10FileHandleElPvmRKNS0_10ReadOptionE", "ReadFile", 1, read_file(P(0), X(1), I64(2), P(3), X(4)))
HANDLE("8ReadFileENS0_10FileHandleElPvm", "ReadFile", 0, read_exact(X(0), I64(1), P(2), X(3)))
HANDLE("8ReadFileENS0_10FileHandleElPvmRKNS0_10ReadOptionE", "ReadFile", 0, read_exact(X(0), I64(1), P(2), X(3)))
HANDLE("9WriteFileENS0_10FileHandleElPKvmRKNS0_11WriteOptionE", "WriteFile", 0, write_file(X(0), I64(1), P(2), X(3), P(4)))
HANDLE("9FlushFileENS0_10FileHandleE", "FlushFile", 0, flush_file(X(0)))
HANDLE("11GetFileSizeEPlNS0_10FileHandleE", "GetFileSize", 1, file_size(P(0), X(1)))
HANDLE("11SetFileSizeENS0_10FileHandleEl", "SetFileSize", 0, set_file_size(X(0), I64(1)))
CALL("15GetFileOpenModeENS0_10FileHandleE", ret_x(c, (uint32_t)open_mode(X(0))))
HANDLE("10QueryRangeEPNS0_14QueryRangeInfoENS0_10FileHandleEll", "QueryRange", 1, query_range(P(0), X(1), I64(2)))
// files and folders by their path
PATH("12GetEntryTypeEPNS0_18DirectoryEntryTypeEPKc", "GetEntryType", 1, entry_type(P(0), P(1)))
PATH("10CreateFileEPKcl", "CreateFile", 0, create_file(P(0), I64(1)))
PATH("10CreateFileEPKcli", "CreateFile", 0, create_file(P(0), I64(1)))   // its option splits files of 4 GiB, for FAT
PATH("10DeleteFileEPKc", "DeleteFile", 0, delete_file(P(0)))
PATH("10RenameFileEPKcS2_", "RenameFile", 0, rename_entry(P(0), P(1), 0))
OPEN("14ReadFileAtOnceEPKcPvm", "ReadFileAtOnce", 0, read_file_at_once(P(0), P(1), X(2)))
PATH("24CreateAndWriteFileAtOnceEPKcPKvm", "CreateAndWriteFileAtOnce", 0, create_and_write_file_at_once(P(0), P(1), X(2)))
PATH("15CreateDirectoryEPKc", "CreateDirectory", 0, create_directory(P(0)))
PATH("15DeleteDirectoryEPKc", "DeleteDirectory", 0, delete_directory(P(0)))
PATH("26DeleteDirectoryRecursivelyEPKc", "DeleteDirectoryRecursively", 0, delete_recursive(P(0)))
PATH("25CleanDirectoryRecursivelyEPKc", "CleanDirectoryRecursively", 0, clean_recursive(P(0)))
PATH("15RenameDirectoryEPKcS2_", "RenameDirectory", 0, rename_entry(P(0), P(1), 1))
// open folders
OPEN("13OpenDirectoryEPNS0_15DirectoryHandleEPKci", "OpenDirectory", 1, open_directory(P(0), P(1), I32(2)))
HANDLE("13ReadDirectoryEPlPNS0_14DirectoryEntryENS0_15DirectoryHandleEl", "ReadDirectory", 2, read_directory(P(0), P(1), X(2), I64(3)))
HANDLE("22GetDirectoryEntryCountEPlNS0_15DirectoryHandleE", "GetDirectoryEntryCount", 1, entry_count(P(0), X(1)))
CALL("14CloseDirectoryENS0_15DirectoryHandleE", close_directory(X(0)))
// what a file or a volume is like
PATH("24GetFileTimeStampForDebugEPNS0_13FileTimeStampEPKc", "GetFileTimeStampForDebug", 1, time_stamp(P(0), P(1), TIME_STAMP))
PATH("27GetFileTimeStampRawForDebugEPNS0_16FileTimeStampRawEPKc", "GetFileTimeStampRawForDebug", 1, time_stamp(P(0), P(1), sizeof(FileTimeStampRaw)))
PATH("16GetFreeSpaceSizeEPlPKc", "GetFreeSpaceSize", 1, free_space(P(0), P(1)))
PATH("17GetTotalSpaceSizeEPlPKc", "GetTotalSpaceSize", 1, total_space(P(0), P(1)))
