// plat_fs_list on real folders, with a listing that breaks off part way.
#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
static HANDLE fault_handle = INVALID_HANDLE_VALUE;
static wchar_t fault_pattern[2048];
static int fault_mode, delivered;
static int ordinary(const wchar_t *s) { return wcscmp(s, L".") && wcscmp(s, L".."); }
static HANDLE WINAPI fixture_first(LPCWSTR pattern, LPWIN32_FIND_DATAW data) {
    HANDLE h = FindFirstFileW(pattern, data);
    if (fault_mode && !wcscmp(pattern, fault_pattern)) {
        fault_handle = h;
        delivered = h != INVALID_HANDLE_VALUE && ordinary(data->cFileName);
    } else {
        fault_handle = INVALID_HANDLE_VALUE;
    }
    return h;
}
static BOOL WINAPI fixture_next(HANDLE h, LPWIN32_FIND_DATAW data) {
    if (fault_mode && h == fault_handle && delivered) {
        SetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }
    BOOL ok = FindNextFileW(h, data);
    if (ok && h == fault_handle && ordinary(data->cFileName)) delivered++;
    return ok;
}
#define FindFirstFileW fixture_first
#define FindNextFileW fixture_next
#include "platform/win32.c"
#undef FindFirstFileW
#undef FindNextFileW
#else
#include <dirent.h>
#include <sys/stat.h>
static DIR *fault_dir;
static char fault_path[2048];
static int fault_mode, delivered;
static DIR *fixture_opendir(const char *path) {
    DIR *d = opendir(path);
    if (fault_mode && !strcmp(path, fault_path)) fault_dir = d, delivered = 0;
    else fault_dir = NULL;
    return d;
}
static struct dirent *fixture_readdir(DIR *d) {
    if (fault_mode == 1 && d == fault_dir && delivered) { errno = EIO; return NULL; }
    struct dirent *e = readdir(d);
    if (e && d == fault_dir && strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) delivered++;
    return e;
}
static int fixture_fstatat(int fd, const char *name, struct stat *st, int flags) {
    if (fault_mode == 2 && fault_dir && fd == dirfd(fault_dir)) { errno = EIO; return -1; }
    return fstatat(fd, name, st, flags);
}
#define opendir fixture_opendir
#define readdir fixture_readdir
#define fstatat fixture_fstatat
#include "platform/linux.c"
#undef opendir
#undef readdir
#undef fstatat
#endif

static int checks, failures;
#define EXPECT(c, name) do { checks++; if (!(c)) { failures++; printf("FAIL %s\n", name); } } while (0)

static void inject(const char *path, int mode) {
    fault_mode = mode;
    delivered = 0;
#ifdef _WIN32
    fault_handle = INVALID_HANDLE_VALUE;
    wchar_t dir[1800];
    assert(MultiByteToWideChar(CP_UTF8, 0, path, -1, dir, 1800));
    swprintf(fault_pattern, 2048, L"%ls\\*", dir);
#else
    fault_dir = NULL;
    snprintf(fault_path, sizeof fault_path, "%s", path);
#endif
}
static void poison_error(void) {
#ifdef _WIN32
    SetLastError(ERROR_ACCESS_DENIED);
#else
    errno = EIO;
#endif
}
static int count_entry(const char *name, int kind, uint64_t size, void *arg) {
    (void)name; (void)kind; (void)size;
    ++*(int *)arg;
    poison_error();
    return 1;
}
static int stop_entry(const char *name, int kind, uint64_t size, void *arg) {
    count_entry(name, kind, size, arg);
    return 0;
}
int main(int argc, char **argv) {
    assert(argc == 2);
    char path[1100];
    for (const char *name = "ab"; *name; name++) {
        snprintf(path, sizeof path, "%s/%c", argv[1], *name);
        FILE *f = fopen(path, "wb");
        assert(f && fputs("x", f) >= 0 && !fclose(f));
    }
    int count = 0;
    EXPECT(plat_fs_list(argv[1], count_entry, &count) == PLAT_FS_OK && count == 2, "normal listing ignores callback error state");
    count = 0;
    EXPECT(plat_fs_list(argv[1], stop_entry, &count) == PLAT_FS_OK && count == 1, "callback stop succeeds");
    inject(argv[1], 1);
    count = 0;
    EXPECT(plat_fs_list(argv[1], count_entry, &count) != PLAT_FS_OK && count == 1, "enumeration error is not successful partial listing");
#ifndef _WIN32
    inject(argv[1], 2);
    count = 0;
    EXPECT(plat_fs_list(argv[1], count_entry, &count) != PLAT_FS_OK && count == 0, "metadata failure is not skipped");
#endif
    inject(argv[1], 0);
    count = 0;
    EXPECT(plat_fs_list(argv[1], count_entry, &count) == PLAT_FS_OK && count == 2, "the next listing is whole");
    printf("directory enumeration: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
