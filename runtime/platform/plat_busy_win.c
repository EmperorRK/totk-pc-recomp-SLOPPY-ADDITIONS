// Who keeps a folder from being renamed on Windows (platform.h, plat_fs_busy_reason). The Restart Manager, which
// installers ask for the programs to close, knows by file; a folder counts as held when a file somewhere in it is.
#include "plat_win.h"
#include <restartmanager.h>
#include <stdlib.h>
#include <string.h>

enum { FILES = 256, NAMED = 8 };
typedef struct {
    const char *dir;
    UINT n;
    const wchar_t *path[FILES];
} Files;

static int gather(const char *name, int kind, uint64_t size, void *ctx) {
    (void)size;
    Files *f = ctx;
    if (kind == PLAT_FS_LINK) return 1;
    size_t room = strlen(f->dir) + strlen(name) + 2;
    char *path = malloc(room);
    if (!path) return 0;
    snprintf(path, room, "%s\\%s", f->dir, name);
    if (kind == PLAT_FS_DIR) {
        const char *above = f->dir;
        f->dir = path;
        plat_fs_list(path, gather, f);
        f->dir = above;
    } else {
        wchar_t *wide = malloc(room * sizeof *wide);   // never more characters than UTF-8 bytes
        if (wide && MultiByteToWideChar(CP_UTF8, 0, path, -1, wide, (int)room)) f->path[f->n++] = wide;
        else free(wide);
    }
    free(path);
    return f->n < FILES;
}

static struct {
    DWORD(WINAPI *start)(DWORD *session, DWORD flags, WCHAR *key);
    DWORD(WINAPI *add)(DWORD session, UINT files, const wchar_t **paths, UINT, RM_UNIQUE_PROCESS *, UINT, const wchar_t **);
    DWORD(WINAPI *list)(DWORD session, UINT *needed, UINT *n, RM_PROCESS_INFO *, DWORD *reasons);
    DWORD(WINAPI *end)(DWORD session);
    int all;
} manager;
static void manager_load(void *unused) {
    (void)unused;
    void *lib = plat_lib_open("rstrtmgr.dll"), **to[] = {(void **)&manager.start, (void **)&manager.add, (void **)&manager.list, (void **)&manager.end};
    static const char *const names[] = {"RmStartSession", "RmRegisterResources", "RmGetList", "RmEndSession"};
    manager.all = 1;
    for (int i = 0; i < 4; i++) manager.all &= (*to[i] = plat_lib_sym(lib, names[i])) != NULL;
}

static void name_holders(const Files *f, char *out, size_t cap) {
    static PlatOnce once = PLAT_ONCE_INIT;
    plat_once(&once, manager_load, NULL);
    DWORD session, reasons;
    WCHAR key[CCH_RM_SESSION_KEY + 1] = L"";
    if (!f->n || !manager.all || manager.start(&session, 0, key)) return;
    RM_PROCESS_INFO who[NAMED];
    UINT n = NAMED, needed = 0;
    DWORD e = manager.add(session, f->n, (const wchar_t **)f->path, 0, NULL, 0, NULL);
    if (!e) e = manager.list(session, &needed, &n, who, &reasons);
    manager.end(session);
    if (e == ERROR_MORE_DATA) snprintf(out, cap, "%u programs hold files in it", needed);
    if (e) return;
    size_t at = 0;
    for (UINT i = 0; i < n && at < cap; i++) {
        char name[3 * CCH_RM_MAX_APP_NAME + 1];
        if (!WideCharToMultiByte(CP_UTF8, 0, who[i].strAppName, -1, name, sizeof name, NULL, NULL)) strcpy(name, "?");
        at += (size_t)snprintf(out + at, cap - at, "%s%s %lu", i ? ", " : "", name, who[i].Process.dwProcessId);
    }
}

void plat_fs_busy_reason(const char *dir, char *out, size_t cap) {
    if (!cap) return;
    *out = 0;
    Wide wide;
    if (!widen(dir, &wide)) return;
    // A rename needs the right to delete the folder, which one made by a run as administrator can refuse.
    HANDLE h = CreateFileW(wide.s, DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        if (GetLastError() == ERROR_ACCESS_DENIED) snprintf(out, cap, "no permission to rename it");
        return;
    }
    CloseHandle(h);
    char full[PLAT_PATH_MAX];   // with backslashes only, as the Restart Manager wants
    Files f = {.dir = full};
    if (plat_full_path(dir, full, sizeof full)) plat_fs_list(full, gather, &f);
    name_holders(&f, out, cap);
    for (UINT i = 0; i < f.n; i++) free((void *)f.path[i]);
}
