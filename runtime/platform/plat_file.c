// Files, the part that is the same on every system: whole files, replacing one safely, lists, folders (platform.h,
// "files" and "the host file system").
#include "plat_file.h"
#include <stdlib.h>
#include <string.h>

// ---- opening
PlatFile *plat_file_open(const char *path) { return plat_os_open(path, OPEN_READ | KEEP_CONTENT | KEEP_NAME, NULL); }
PlatFile *plat_file_open_shared(const char *path) { return plat_os_open(path, OPEN_READ, NULL); }
PlatFile *plat_file_open_unbuffered(const char *path) {
    return plat_os_open(path, OPEN_READ | KEEP_CONTENT | KEEP_NAME | OPEN_UNCACHED, NULL);
}
PlatFile *plat_fs_open(const char *path, int write, int *err) { return plat_os_open(path, OPEN_READ | (write ? OPEN_WRITE : 0), err); }
PlatFile *plat_fs_create(const char *path, int *err) { return plat_os_open(path, OPEN_WRITE | OPEN_NEW | OPEN_ALONE, err); }

// ---- what is there
int plat_file_exists(const char *path) {
    PlatOsInfo i;
    return plat_os_info(path, &i) && !i.is_dir;
}
int plat_dir_exists(const char *path) {
    PlatOsInfo i;
    return plat_os_info(path, &i) && i.is_dir;
}
int plat_fs_is_dir(const char *path) { return plat_dir_exists(path); }
int64_t plat_file_size(const char *path) {
    PlatOsInfo i;
    return plat_os_info(path, &i) ? (int64_t)i.size : -1;
}
int plat_fs_mtime(const char *path, int64_t *posix_seconds) {
    PlatOsInfo i;
    if (!plat_os_info(path, &i)) return 0;
    *posix_seconds = i.mtime;
    return 1;
}

// ---- whole files
uint8_t *plat_file_read(const char *path, uint64_t *size) {
    const uint64_t LIMIT = 1u << 30;
    PlatFile *f = plat_os_open(path, OPEN_READ, NULL);
    if (!f) return NULL;
    PlatFileId id;
    uint8_t *data = plat_file_id(f, &id) && id.size && id.size < LIMIT ? malloc(id.size + 1) : NULL;
    uint64_t have = 0;
    for (int64_t got = 1; data && have < id.size && got > 0; have += got > 0 ? (uint64_t)got : 0)
        got = plat_file_pread(f, data + have, (uint32_t)(id.size - have), have);
    plat_file_close(f);
    if (!data) return NULL;
    if (have < id.size) {   // an error, or somebody made it shorter meanwhile
        free(data);
        return NULL;
    }
    data[have] = 0;
    *size = have;
    return data;
}

// Writes data as the whole new content of path and closes it.
static int put(const char *path, const void *data, size_t n, int durable) {
    PlatFile *f = plat_os_open(path, OPEN_WRITE | OPEN_EMPTY | OPEN_ALONE, NULL);
    if (!f) return 0;
    size_t done = 0;
    for (int64_t k = 1; done < n && k > 0; done += k > 0 ? (size_t)k : 0) {
        size_t left = n - done;
        k = plat_file_pwrite(f, (const char *)data + done, left < 1u << 30 ? (uint32_t)left : 1u << 30, done);
    }
    int ok = done == n && (!durable || plat_file_fsync(f));
    plat_file_close(f);
    return ok;
}

int plat_file_write(const char *path, const void *data, size_t n) { return put(path, data, n, 0); }

// The new content goes into a file of this thread's own beside the old one and then takes its name in one step.
static int put_beside(const char *path, const void *data, size_t n, int durable) {
    size_t room = strlen(path) + 32;
    char *beside = plat_os_writable(path) ? malloc(room) : NULL;
    if (!beside) return 0;
    snprintf(beside, room, "%s.%u.%u.tmp", path, plat_process_id(), plat_thread_id());
    int ok = put(beside, data, n, durable) && plat_os_replace(beside, path, durable);
    if (!ok) plat_file_delete(beside);
    free(beside);
    return ok;
}
int plat_file_write_atomic(const char *path, const void *data, size_t n) { return put_beside(path, data, n, 1); }
int plat_file_write_volatile(const char *path, const void *data, size_t n) { return put_beside(path, data, n, 0); }
int plat_file_replace(const char *from, const char *to) { return plat_os_replace(from, to, 1); }

int plat_file_flush(const char *path) {
    PlatFile *f = plat_os_open(path, OPEN_WRITE | KEEP_CONTENT | KEEP_NAME, NULL);
    int ok = f && plat_file_fsync(f);
    plat_file_close(f);
    return ok;
}

int plat_file_truncate(const char *path, uint64_t size) {
    PlatFile *f = plat_os_open(path, OPEN_WRITE | OPEN_ALONE, NULL);
    int ok = f && plat_file_set_size(f, size) == PLAT_FS_OK;
    plat_file_close(f);
    return ok;
}

// ---- folders
// Most often only the last folder is missing, or none: that one is tried first, and its parents only when it has none.
static void make_dir(char *path) {
    if (plat_fs_mkdir(path) != PLAT_FS_NOT_FOUND) return;
    char *cut = plat_last_sep(path);
    if (!cut || cut == path) return;
    char sep = *cut;
    *cut = 0;
    make_dir(path);
    *cut = sep;
    plat_fs_mkdir(path);
}
void plat_file_mkdir_p(const char *path) {
    char *own = malloc(strlen(path) + 1);
    if (own) make_dir(strcpy(own, path));
    free(own);
}

typedef struct {
    const char *dir, *ending;
    int (*cb)(const char *name, void *ctx);
    void *ctx;
} Matching;

static int ends_in(const char *name, const char *ending) {
    size_t n = strlen(name), e = strlen(ending);
    if (n < e) return 0;
    for (name += n - e; *name; name++, ending++) {
        int a = *name, b = *ending;
        if (plat_os_folds_case && a >= 'A' && a <= 'Z') a += 'a' - 'A';
        if (plat_os_folds_case && b >= 'A' && b <= 'Z') b += 'a' - 'A';
        if (a != b) return 0;
    }
    return 1;
}

static int match(const char *name, int kind, uint64_t size, void *ctx) {
    (void)size;
    const Matching *m = ctx;
    if (name[0] == '.' || kind == PLAT_FS_DIR || !ends_in(name, m->ending)) return 1;
    if (kind == PLAT_FS_LINK) {   // a link to a file is as good as the file
        size_t room = strlen(m->dir) + strlen(name) + 2;
        char *path = malloc(room);
        if (!path) return 1;
        snprintf(path, room, "%s/%s", m->dir, name);
        int file = plat_file_exists(path);
        free(path);
        if (!file) return 1;
    }
    return m->cb(name, m->ctx);
}
int plat_file_list(const char *dir, const char *ext, int (*cb)(const char *name, void *ctx), void *ctx) {
    Matching m = {dir, ext, cb, ctx};
    return plat_fs_list(dir, match, &m) == PLAT_FS_OK;
}

// ---- one program per profile folder. The file stays empty and stays there; only the lock on it means anything. It keeps
// its name while it is open, so everybody who comes finds the same file.
PlatProfileLock *plat_profile_lock(const char *dir, int *busy) {
    *busy = 0;
    if (!dir || !*dir) return NULL;
    size_t room = strlen(dir) + 16;
    char *path = malloc(room);
    if (!path) return NULL;
    snprintf(path, room, "%s/.totk.lock", dir);
    plat_file_mkdir_p(dir);
    PlatFile *f = plat_os_open(path, OPEN_READ | OPEN_WRITE | OPEN_ANY | KEEP_NAME, NULL);
    free(path);
    if (f && plat_os_lock(f, busy)) return (PlatProfileLock *)f;
    plat_file_close(f);
    return NULL;
}
