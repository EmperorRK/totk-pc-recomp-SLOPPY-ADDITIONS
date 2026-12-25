// Files on Windows (plat_file.h, platform.h). Every handle is an overlapped one: only that gives each read and write its
// own offset, without a file position that threads would share.
#include "plat_win.h"
#include <io.h>
#include <stdlib.h>
#include <string.h>

#include "plat_file.h"

const int plat_os_folds_case = 1;

// ---- errors and paths
static __thread DWORD last_error;   // of this thread's last failed plat_fs_* call
int plat_fs_os_error(void) { return (int)last_error; }

static int failed_with(DWORD e) {
    last_error = e;
    switch (e) {
    case ERROR_FILE_NOT_FOUND: case ERROR_PATH_NOT_FOUND: case ERROR_DIRECTORY: return PLAT_FS_NOT_FOUND;
    case ERROR_FILE_EXISTS: case ERROR_ALREADY_EXISTS: return PLAT_FS_EXISTS;
    case ERROR_DIR_NOT_EMPTY: return PLAT_FS_NOT_EMPTY;
    case ERROR_ACCESS_DENIED: case ERROR_SHARING_VIOLATION: return PLAT_FS_BUSY;
    case ERROR_NOT_SAME_DEVICE: return PLAT_FS_XDEV;
    }
    return PLAT_FS_ERROR;
}
static int done(BOOL ok) { return ok ? PLAT_FS_OK : failed_with(GetLastError()); }

int plat_full_path(const char *path, char *out, size_t cap) {
    Wide given, full;
    if (!widen(path, &given)) return 0;
    DWORD n = GetFullPathNameW(given.s, WIDE_ROOM, full.s, NULL);
    return n && n < WIDE_ROOM && narrow(full.s, -1, out, cap);
}

int plat_temp_dir(char *out, size_t cap) {
    Wide w;
    DWORD n = GetTempPathW(WIDE_ROOM, w.s);   // ends in a separator
    if (!n || n >= WIDE_ROOM) return 0;
    while (n > 1 && (w.s[n - 1] == L'\\' || w.s[n - 1] == L'/')) w.s[--n] = 0;
    return narrow(w.s, -1, out, cap);
}

// ---- open files
PlatFile *plat_os_open(const char *path, int how, int *err) {
    Wide w;
    DWORD access = (how & OPEN_READ ? GENERIC_READ : 0) | (how & OPEN_WRITE ? GENERIC_WRITE : 0);
    DWORD share = how & OPEN_ALONE ? 0
                : FILE_SHARE_READ | (how & KEEP_CONTENT ? 0 : FILE_SHARE_WRITE) | (how & KEEP_NAME ? 0 : FILE_SHARE_DELETE);
    DWORD make = how & OPEN_NEW ? CREATE_NEW : how & OPEN_EMPTY ? CREATE_ALWAYS : how & OPEN_ANY ? OPEN_ALWAYS : OPEN_EXISTING;
    DWORD flags = FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED | (how & OPEN_UNCACHED ? FILE_FLAG_NO_BUFFERING : 0);
    HANDLE h = widen(path, &w) ? CreateFileW(w.s, access, share, NULL, make, flags, NULL) : INVALID_HANDLE_VALUE;
    if (h != INVALID_HANDLE_VALUE) return h;
    int why = failed_with(GetLastError());
    if (err) *err = why;
    return NULL;
}

void plat_file_close(PlatFile *f) {
    if (f) CloseHandle(f);
}

// A transfer waits for its own end on an event of the calling thread; without one it would wait on the handle, which
// any other thread's transfer also signals.
static __thread HANDLE transfer_end;
void plat_win_file_thread_end(void) {
    if (transfer_end) CloseHandle(transfer_end);
    transfer_end = NULL;
}

static int transfer(PlatFile *f, void *to, const void *from, uint32_t n, uint64_t off, DWORD *moved) {   // or the error
    if (!transfer_end && !(transfer_end = CreateEventW(NULL, TRUE, FALSE, NULL))) return (int)GetLastError();
    OVERLAPPED o = {.Offset = (DWORD)off, .OffsetHigh = (DWORD)(off >> 32), .hEvent = transfer_end};
    *moved = 0;
    if (to ? ReadFile(f, to, n, moved, &o) : WriteFile(f, from, n, moved, &o)) return 0;
    if (GetLastError() == ERROR_IO_PENDING && GetOverlappedResult(f, &o, moved, TRUE)) return 0;
    return (int)GetLastError();
}

int64_t plat_file_pread(PlatFile *f, void *buf, uint32_t n, uint64_t off) {
    DWORD got;
    int e = transfer(f, buf, NULL, n, off, &got);
    return !e ? (int64_t)got : e == ERROR_HANDLE_EOF ? 0 : e == ERROR_NOACCESS ? -2 : -1;
}

int64_t plat_file_pwrite(PlatFile *f, const void *buf, uint32_t n, uint64_t off) {
    DWORD put;
    return transfer(f, NULL, buf, n, off, &put) ? -1 : (int64_t)put;
}

int plat_file_set_size(PlatFile *f, uint64_t size) {
    FILE_END_OF_FILE_INFO end = {.EndOfFile.QuadPart = (LONGLONG)size};
    return done(SetFileInformationByHandle(f, FileEndOfFileInfo, &end, sizeof end));
}
int plat_file_fsync(PlatFile *f) { return FlushFileBuffers(f) != 0; }
int plat_file_sync(FILE *f) { return !fflush(f) && !_commit(_fileno(f)); }

int plat_file_id(PlatFile *f, PlatFileId *out) {
    BY_HANDLE_FILE_INFORMATION i;
    if (!GetFileInformationByHandle(f, &i)) return 0;
    out->volume = i.dwVolumeSerialNumber;
    out->file_id = (uint64_t)i.nFileIndexHigh << 32 | i.nFileIndexLow;
    out->size = (uint64_t)i.nFileSizeHigh << 32 | i.nFileSizeLow;
    out->write_time = plat_win_u64(i.ftLastWriteTime);
    out->create_time = plat_win_u64(i.ftCreationTime);
    return 1;
}

const void *plat_file_map(PlatFile *f) {
    HANDLE section = CreateFileMappingW(f, NULL, PAGE_READONLY, 0, 0, NULL);
    if (!section) return NULL;
    const void *view = MapViewOfFile(section, FILE_MAP_READ, 0, 0, 0);
    CloseHandle(section);   // the view holds on to it
    return view;
}

// The byte that stands for the lock lies far behind any content, so a program that copies or reads the file is not
// stopped by it. The companion (installer/companion/saves.py) tests the same byte.
int plat_os_lock(PlatFile *f, int *busy) {
    OVERLAPPED at = {.Offset = 0xfffffffeu, .OffsetHigh = 0x7fffffffu};
    DWORD none;
    if (LockFileEx(f, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &at)) return 1;
    if (GetLastError() == ERROR_IO_PENDING && GetOverlappedResult(f, &at, &none, TRUE)) return 1;
    *busy = GetLastError() == ERROR_LOCK_VIOLATION;
    return 0;
}

// ---- a file that only grows. The offset of all ones means the end of the file at the moment of the write.
PlatAppend *plat_append_open(const char *path) {
    Wide w;
    if (!widen(path, &w)) return NULL;
    HANDLE h = CreateFileW(w.s, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    return h == INVALID_HANDLE_VALUE ? NULL : (PlatAppend *)h;
}
int plat_append_write(PlatAppend *f, const void *data, size_t n) {
    OVERLAPPED end = {.Offset = MAXDWORD, .OffsetHigh = MAXDWORD};
    DWORD put = 0;
    return n <= MAXDWORD && WriteFile(f, data, (DWORD)n, &put, &end) && put == n;
}

// ---- names
#define SHARE_ALL (FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE)
// A handle to the thing itself, folders too, for what is not its content.
static HANDLE handle_to(const Wide *w, DWORD access) {
    return CreateFileW(w->s, access, SHARE_ALL, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
}

int plat_os_info(const char *path, PlatOsInfo *out) {
    Wide w;
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!widen(path, &w) || !GetFileAttributesExW(w.s, GetFileExInfoStandard, &a)) return 0;
    if (a.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {   // perhaps a link, and these are the link's own numbers
        BY_HANDLE_FILE_INFORMATION i;
        HANDLE h = handle_to(&w, 0);
        if (h == INVALID_HANDLE_VALUE) return 0;
        BOOL ok = GetFileInformationByHandle(h, &i);
        CloseHandle(h);
        if (!ok) return 0;
        a = (WIN32_FILE_ATTRIBUTE_DATA){i.dwFileAttributes, i.ftCreationTime, i.ftLastAccessTime, i.ftLastWriteTime, i.nFileSizeHigh, i.nFileSizeLow};
    }
    out->is_dir = (a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    out->size = (uint64_t)a.nFileSizeHigh << 32 | a.nFileSizeLow;
    out->mtime = plat_win_unix_seconds(a.ftLastWriteTime);
    return 1;
}

// Only symbolic links and junctions are links. OneDrive's placeholders and deduplicated files are reparse points too,
// but ordinary files to everybody who opens them.
static int kind_of(DWORD attributes, DWORD tag) {
    if (attributes & FILE_ATTRIBUTE_REPARSE_POINT && (tag == IO_REPARSE_TAG_SYMLINK || tag == IO_REPARSE_TAG_MOUNT_POINT)) return PLAT_FS_LINK;
    return attributes & FILE_ATTRIBUTE_DIRECTORY ? PLAT_FS_DIR : PLAT_FS_FILE;
}

int plat_fs_kind(const char *path) {
    Wide w;
    DWORD a = widen(path, &w) ? GetFileAttributesW(w.s) : INVALID_FILE_ATTRIBUTES;
    if (a == INVALID_FILE_ATTRIBUTES) return PLAT_FS_MISSING;
    if (!(a & FILE_ATTRIBUTE_REPARSE_POINT)) return kind_of(a, 0);
    FILE_ATTRIBUTE_TAG_INFO t;
    HANDLE h = CreateFileW(w.s, 0, SHARE_ALL, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    BOOL ok = h != INVALID_HANDLE_VALUE && GetFileInformationByHandleEx(h, FileAttributeTagInfo, &t, sizeof t);
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    return ok ? kind_of(t.FileAttributes, t.ReparseTag) : PLAT_FS_LINK;   // in doubt nothing below it is touched
}

int plat_os_writable(const char *path) {
    Wide w;
    DWORD a = widen(path, &w) ? GetFileAttributesW(w.s) : INVALID_FILE_ATTRIBUTES;
    return a == INVALID_FILE_ATTRIBUTES || !(a & (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_DIRECTORY));
}

static BOOL set_readonly(const Wide *w, int on) {   // the last error stays as it was unless this fails
    DWORD a = GetFileAttributesW(w->s), want = on ? a | FILE_ATTRIBUTE_READONLY : a & ~(DWORD)FILE_ATTRIBUTE_READONLY;
    return a != INVALID_FILE_ATTRIBUTES && (a == want || SetFileAttributesW(w->s, want));
}
int plat_file_set_readonly(const char *path, int on) {
    Wide w;
    return widen(path, &w) && set_readonly(&w, on);
}

// Gives a file the name of another in one step, also while programs that allow its deletion have the other one open:
// they keep the old content. That is newer than MoveFileEx (Windows 10 1709, NTFS), which waits for them all to close it.
static int take_name(const Wide *from, const Wide *to, int durable) {
    struct { FILE_RENAME_INFO i; wchar_t more[WIDE_ROOM]; } r = {.i.Flags = 1 | 2};   // replace, POSIX semantics
    enum { RENAME_INFO_EX = 22 };
    DWORD n = GetFullPathNameW(to->s, WIDE_ROOM, r.i.FileName, NULL);
    if (!n || n >= WIDE_ROOM) return 0;
    r.i.FileNameLength = n * sizeof(wchar_t);
    HANDLE h = CreateFileW(from->s, DELETE | SYNCHRONIZE, SHARE_ALL, NULL, OPEN_EXISTING,
                           FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS | (durable ? FILE_FLAG_WRITE_THROUGH : 0), NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    BOOL ok = SetFileInformationByHandle(h, (FILE_INFO_BY_HANDLE_CLASS)RENAME_INFO_EX, &r, sizeof r);
    CloseHandle(h);
    return ok;
}

// A virus scanner or the indexer opens a file just written and holds the name for a moment: worth a few short waits
// before the player's settings count as not saved.
int plat_os_replace(const char *from, const char *to, int durable) {
    Wide a, b;
    if (!widen(from, &a) || !widen(to, &b)) return 0;
    for (int wait = 1;; wait *= 2) {
        if (take_name(&a, &b, durable) || MoveFileExW(a.s, b.s, MOVEFILE_REPLACE_EXISTING | (durable ? MOVEFILE_WRITE_THROUGH : 0))) return 1;
        DWORD e = GetLastError();
        if ((e != ERROR_ACCESS_DENIED && e != ERROR_SHARING_VIOLATION) || wait > 16 || !plat_os_writable(to)) return 0;
        Sleep((DWORD)wait);
    }
}

void plat_file_delete(const char *path) {
    Wide w;
    if (widen(path, &w)) DeleteFileW(w.s);
}

int plat_fs_mkdir(const char *path) {
    Wide w;
    return done(widen(path, &w) && CreateDirectoryW(w.s, NULL));
}

// Windows does not delete what is marked read-only. The game's files copied from elsewhere may be: the mark goes first.
int plat_fs_rmdir(const char *path) {
    Wide w;
    return done(widen(path, &w) && (RemoveDirectoryW(w.s) || (GetLastError() == ERROR_ACCESS_DENIED && set_readonly(&w, 0) && RemoveDirectoryW(w.s))));
}
int plat_fs_unlink(const char *path) {
    Wide w;
    return done(widen(path, &w) && (DeleteFileW(w.s) || (GetLastError() == ERROR_ACCESS_DENIED && set_readonly(&w, 0) && DeleteFileW(w.s))));
}

int plat_fs_rename(const char *from, const char *to, int durable) {
    Wide a, b;
    return done(widen(from, &a) && widen(to, &b) && MoveFileExW(a.s, b.s, durable ? MOVEFILE_WRITE_THROUGH : 0));
}
int plat_fs_link(const char *existing, const char *path) {
    Wide a, b;
    return done(widen(existing, &a) && widen(path, &b) && CreateHardLinkW(b.s, a.s, NULL));
}

int plat_fs_links(const char *path) {
    Wide w;
    BY_HANDLE_FILE_INFORMATION i;
    HANDLE h = widen(path, &w) ? handle_to(&w, 0) : INVALID_HANDLE_VALUE;
    if (h == INVALID_HANDLE_VALUE) return 0;
    int links = GetFileInformationByHandle(h, &i) ? (int)i.nNumberOfLinks : 0;
    CloseHandle(h);
    return links;
}

void plat_fs_sync_dir(const char *path) {   // NTFS keeps a journal of names; this asks for it to be written
    Wide w;
    HANDLE h = widen(path, &w) ? handle_to(&w, GENERIC_WRITE) : INVALID_HANDLE_VALUE;
    if (h == INVALID_HANDLE_VALUE) return;
    FlushFileBuffers(h);
    CloseHandle(h);
}

int plat_fs_space(const char *path, uint64_t *free_bytes, uint64_t *total_bytes) {
    Wide w;
    ULARGE_INTEGER ours, all;
    if (!widen(path, &w) || !GetDiskFreeSpaceExW(w.s, &ours, &all, NULL)) return 0;
    *free_bytes = ours.QuadPart;
    *total_bytes = all.QuadPart;
    return 1;
}

// ---- lists. Windows can list a folder with everything a file's identity needs, where opening each file of a large mods
// folder takes 26 times as long (0.10 s against 2.6 s for 47,704 files, NTFS with Defender on).
typedef struct {
    int (*sized)(const char *name, int kind, uint64_t size, void *ctx);             // one of the two
    int (*named)(const char *name, int kind, const PlatFileId *id, void *ctx);
    void *ctx;
    char name[1024];
} Listing;

static int is_dots(const wchar_t *s, size_t n) { return s[0] == L'.' && (n == 1 || (n == 2 && s[1] == L'.')); }

// Hands over one entry: 1 to go on, 0 to stop, -1 when its name has no UTF-8.
static int hand_over(Listing *l, const wchar_t *name, size_t n, int kind, uint64_t size, const PlatFileId *id) {
    if (is_dots(name, n)) return 1;
    if (!narrow(name, (int)n, l->name, sizeof l->name)) return -1;
    return (l->sized ? l->sized(l->name, kind, size, l->ctx) : l->named(l->name, kind, id, l->ctx)) != 0;
}

// The way every file system knows, without identities.
static int list_plain(Wide *dir, Listing *l) {
    WIN32_FIND_DATAW e;
    size_t n = wcslen(dir->s);
    if (n + 3 > WIDE_ROOM) return failed_with(ERROR_FILENAME_EXCED_RANGE);
    wcscpy(dir->s + n, L"\\*");
    HANDLE h = FindFirstFileW(dir->s, &e);
    if (h == INVALID_HANDLE_VALUE) return failed_with(GetLastError());
    int go, result = PLAT_FS_OK;
    do go = hand_over(l, e.cFileName, wcslen(e.cFileName), kind_of(e.dwFileAttributes, e.dwReserved0),
                      (uint64_t)e.nFileSizeHigh << 32 | e.nFileSizeLow, NULL);
    while (go > 0 && FindNextFileW(h, &e));
    if (go < 0) result = PLAT_FS_ERROR;
    else if (go && GetLastError() != ERROR_NO_MORE_FILES) result = failed_with(GetLastError());
    FindClose(h);
    return result;
}

// Some file systems give other identities in a list than for an open file. The first file of each list is opened to see;
// it may just have been changed or deleted, so the next ones get a chance before the list counts as useless.
static int same_when_open(const Wide *dir, const FILE_ID_BOTH_DIR_INFO *e, const PlatFileId *listed) {
    Wide path = *dir;
    size_t n = wcslen(path.s), k = e->FileNameLength / sizeof *path.s;
    if (n + 1 + k + 1 > WIDE_ROOM) return 0;
    path.s[n] = L'\\';
    memcpy(path.s + n + 1, e->FileName, k * sizeof *path.s);
    path.s[n + 1 + k] = 0;
    PlatFileId open;
    HANDLE h = CreateFileW(path.s, GENERIC_READ, SHARE_ALL, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    int same = plat_file_id((PlatFile *)h, &open) && !memcmp(&open, listed, sizeof open);
    CloseHandle(h);
    return same;
}

static int list(const char *dir, Listing *l) {
    enum { ROOM = 64 << 10 };
    Wide w;
    HANDLE h = widen(dir, &w) ? handle_to(&w, FILE_LIST_DIRECTORY) : INVALID_HANDLE_VALUE;
    if (h == INVALID_HANDLE_VALUE) return failed_with(GetLastError());
    char *part = malloc(ROOM);
    if (!part || !GetFileInformationByHandleEx(h, FileIdBothDirectoryRestartInfo, part, ROOM)) {
        free(part);   // not a folder, or a file system without this list: the plain one says which
        CloseHandle(h);
        return list_plain(&w, l);
    }
    DWORD volume = 0;
    int ids = 0, chances = l->named && GetVolumeInformationByHandleW(h, NULL, 0, &volume, NULL, NULL, NULL, 0) ? 5 : 0;
    int go = 1, result = PLAT_FS_OK;
    do {
        const FILE_ID_BOTH_DIR_INFO *e = (const void *)part;
        for (;; e = (const void *)((const char *)e + e->NextEntryOffset)) {
            int kind = kind_of(e->FileAttributes, e->EaSize);   // which holds a reparse point's tag
            PlatFileId id = {volume, (uint64_t)e->FileId.QuadPart, (uint64_t)e->EndOfFile.QuadPart, (uint64_t)e->LastWriteTime.QuadPart,
                             (uint64_t)e->CreationTime.QuadPart};
            if (!ids && chances && kind == PLAT_FS_FILE) ids = same_when_open(&w, e, &id), chances--;
            go = hand_over(l, e->FileName, e->FileNameLength / sizeof *e->FileName, kind, id.size, ids && kind == PLAT_FS_FILE ? &id : NULL);
            if (go <= 0 || !e->NextEntryOffset) break;
        }
    } while (go > 0 && GetFileInformationByHandleEx(h, FileIdBothDirectoryInfo, part, ROOM));
    if (go < 0) result = PLAT_FS_ERROR;
    else if (go && GetLastError() != ERROR_NO_MORE_FILES) result = failed_with(GetLastError());
    free(part);
    CloseHandle(h);
    return result;
}

int plat_fs_list(const char *dir, int (*cb)(const char *name, int kind, uint64_t size, void *ctx), void *ctx) {
    Listing l = {.sized = cb, .ctx = ctx};
    return list(dir, &l);
}
int plat_fs_list_ids(const char *dir, int (*cb)(const char *name, int kind, const PlatFileId *id, void *ctx), void *ctx) {
    Listing l = {.named = cb, .ctx = ctx};
    return list(dir, &l);
}
