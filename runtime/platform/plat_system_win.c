// What Windows knows and offers beside files and processes: this program's place, the user's language, fonts, the
// desktop, libraries (platform.h).
#include "plat_win.h"
#include <bcrypt.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// On a laptop with two GPUs the drivers of both makers look for these names among the program's exports and then run it
// on the fast one; NVIDIA's otherwise may not even show its GPU. TOTK_GPU_INDEX still chooses among those shown.
__declspec(dllexport) DWORD NvOptimusEnablement = 1;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;

// ---- this program
uintptr_t plat_exe_base(void) { return (uintptr_t)GetModuleHandleW(NULL); }

int plat_module_of(uintptr_t addr, char *name, size_t cap, uintptr_t *base) {
    HMODULE m;
    Wide path;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (const wchar_t *)addr, &m)) return 0;
    DWORD n = GetModuleFileNameW(m, path.s, WIDE_ROOM);
    if (!n || n >= WIDE_ROOM) return 0;
    *base = (uintptr_t)m;
    const wchar_t *file = wcsrchr(path.s, L'\\');
    return narrow(file ? file + 1 : path.s, -1, name, cap);
}

int plat_exe_path(char *out, size_t cap) {
    Wide path;
    DWORD n = GetModuleFileNameW(NULL, path.s, WIDE_ROOM);
    return n && n < WIDE_ROOM && narrow(path.s, -1, out, cap);
}

int plat_exe_dir_wide(wchar_t *out, size_t cap) {
    DWORD n = GetModuleFileNameW(NULL, out, (DWORD)cap);
    wchar_t *cut = n && n < cap ? wcsrchr(out, L'\\') : NULL;
    if (cut) cut[1] = 0;
    return cut != NULL;
}

int plat_stderr_path(char *out, size_t cap) {
    Wide path;
    HANDLE h = GetStdHandle(STD_ERROR_HANDLE);
    if (GetFileType(h) != FILE_TYPE_DISK) return 0;
    DWORD n = GetFinalPathNameByHandleW(h, path.s, WIDE_ROOM, 0);
    const wchar_t *from = path.s;
    if (!n || n >= WIDE_ROOM) return 0;
    if (!wcsncmp(from, L"\\\\?\\UNC\\", 8)) *(wchar_t *)(from += 6) = L'\\';   // \\?\UNC\server\share is \\server\share
    else if (!wcsncmp(from, L"\\\\?\\", 4)) from += 4;
    return narrow(from, -1, out, cap);
}

// Reads the system's copy. plat_setenv changes the C library's, which passes it on to the system's.
size_t plat_getenv(const char *name, char *out, size_t cap) {
    Wide n, v;
    DWORD k = widen(name, &n) ? GetEnvironmentVariableW(n.s, v.s, WIDE_ROOM) : 0;
    return k && k < WIDE_ROOM && narrow(v.s, -1, out, cap) ? strlen(out) : 0;
}
int plat_setenv(const char *name, const char *value) { return !_putenv_s(name, value ? value : ""); }   // empty removes it

int plat_random(void *out, size_t n) { return n <= ULONG_MAX && !BCryptGenRandom(NULL, out, (ULONG)n, BCRYPT_USE_SYSTEM_PREFERRED_RNG); }

// ---- the system
static FARPROC of_ntdll(const char *name) { return GetProcAddress(GetModuleHandleW(L"ntdll.dll"), name); }
int plat_is_wine(void) { return of_ntdll("wine_get_version") != NULL; }

int plat_os_version(char *out, size_t cap) {   // the documented calls answer with what a program was made for
    LONG(NTAPI *get)(OSVERSIONINFOW *) = (void *)of_ntdll("RtlGetVersion");
    OSVERSIONINFOW v = {.dwOSVersionInfoSize = sizeof v};
    if (!get || get(&v)) return 0;
    DWORD update = 0, size = sizeof update;   // changes with every monthly update, the build number does not
    RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"UBR", RRF_RT_REG_DWORD, NULL, &update, &size);
    int n = snprintf(out, cap, "Windows %lu.%lu.%lu", v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber);
    if (update && n > 0 && (size_t)n < cap) snprintf(out + n, cap - (size_t)n, ".%lu", update);
    return 1;
}

int plat_screen_size(int *w, int *h) {   // in the monitor's own pixels, however large the user has made the desktop's text
    DEVMODEW mode = {.dmSize = sizeof mode};
    if (!EnumDisplaySettingsW(NULL, ENUM_CURRENT_SETTINGS, &mode) || !mode.dmPelsWidth || !mode.dmPelsHeight) return 0;
    *w = (int)mode.dmPelsWidth;
    *h = (int)mode.dmPelsHeight;
    return 1;
}

static char ui_language[LOCALE_NAME_MAX_LENGTH * 3], user_locale[LOCALE_NAME_MAX_LENGTH * 3];
static void ask_languages(void *unused) {
    (void)unused;
    wchar_t w[LOCALE_NAME_MAX_LENGTH];
    if (LCIDToLocaleName(GetUserDefaultUILanguage(), w, LOCALE_NAME_MAX_LENGTH, 0)) narrow(w, -1, ui_language, sizeof ui_language);
    if (GetUserDefaultLocaleName(w, LOCALE_NAME_MAX_LENGTH)) narrow(w, -1, user_locale, sizeof user_locale);
}
static const char *language(const char *which) {
    static PlatOnce once = PLAT_ONCE_INIT;
    plat_once(&once, ask_languages, NULL);
    return which;
}
const char *plat_ui_language(void) { return language(ui_language); }
const char *plat_user_locale(void) { return language(user_locale); }

int plat_font_path(const char *lang, char *out, size_t cap) {   // the first there: Windows installs some with their language only
    static const char *const fonts[][2] = {
        {"ja", "YuGothM.ttc"}, {"ja", "meiryo.ttc"}, {"ja", "msgothic.ttc"}, {"ko", "malgun.ttf"}, {"ko", "gulim.ttc"},
        {"zh-Hans", "msyh.ttc"}, {"zh-Hans", "simsun.ttc"}, {"zh-Hant", "msjh.ttc"}, {"zh-Hant", "mingliu.ttc"}};
    char windows[PLAT_PATH_MAX];
    Wide w;
    UINT n = GetWindowsDirectoryW(w.s, WIDE_ROOM);
    if (!n || n >= WIDE_ROOM || !narrow(w.s, -1, windows, sizeof windows)) return 0;
    for (size_t i = 0; i < sizeof fonts / sizeof *fonts; i++)
        if (!strcmp(lang, fonts[i][0]) && (size_t)snprintf(out, cap, "%s\\Fonts\\%s", windows, fonts[i][1]) < cap && plat_file_exists(out)) return 1;
    return 0;
}

// ---- the desktop
int plat_clipboard_set(const char *utf8) {
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, NULL, 0);
    HGLOBAL text = n ? GlobalAlloc(GMEM_MOVEABLE, (size_t)n * sizeof(wchar_t)) : NULL;
    wchar_t *to = text ? GlobalLock(text) : NULL;
    if (to) {
        MultiByteToWideChar(CP_UTF8, 0, utf8, -1, to, n);
        GlobalUnlock(text);
    }
    // The clipboard takes data only from its owner, and only a window can be that: one that nobody sees will do.
    HWND owner = to ? CreateWindowExW(0, L"STATIC", NULL, 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, NULL, NULL) : NULL;
    int ok = 0;
    if (owner && OpenClipboard(owner)) {
        ok = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, text);
        CloseClipboard();
    }
    if (owner) DestroyWindow(owner);
    if (text && !ok) GlobalFree(text);   // else it belongs to the clipboard now
    return ok;
}

// The shell may take seconds to answer, so a thread asks it.
static void shell_open(void *what) {
    ShellExecuteW(NULL, L"open", ((const Wide *)what)->s, NULL, NULL, SW_SHOWNORMAL);
    free(what);
}
static int open_apart(const char *what) {
    Wide *w = malloc(sizeof *w);
    if (w && widen(what, w) && plat_thread_spawn(shell_open, w, "shell", 0)) return 1;
    free(w);
    return 0;
}
int plat_open_folder(const char *path) { return plat_dir_exists(path) && open_apart(path); }
int plat_open_url(const char *url) { return !strncmp(url, "https://", 8) && open_apart(url); }   // the shell would also start a program named here

// ---- libraries
void *plat_lib_open(const char *name) {   // a bare name from the system's folder only: not one that lies beside a mod
    Wide w;
    return widen(name, &w) ? LoadLibraryExW(w.s, NULL, strpbrk(name, "/\\") ? 0 : LOAD_LIBRARY_SEARCH_SYSTEM32) : NULL;
}
void *plat_lib_sym(void *lib, const char *name) { return lib ? (void *)GetProcAddress(lib, name) : NULL; }
void plat_lib_error(char *out, size_t cap) { snprintf(out, cap, "error %lu", GetLastError()); }

int plat_ngx_core_path(char *out, size_t cap) {
    Wide folder;
    DWORD size = sizeof folder;
    char path[PLAT_PATH_MAX];
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\NVIDIA Corporation\\Global\\NGXCore", L"FullPath", RRF_RT_REG_SZ, NULL, folder.s, &size)) return 0;
    return narrow(folder.s, -1, path, sizeof path) && (size_t)snprintf(out, cap, "%s\\_nvngx.dll", path) < cap;
}
