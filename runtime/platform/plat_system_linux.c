// What Linux knows and offers beside files and processes: this program's place, the user's language, the desktop,
// libraries (platform.h). Fonts are in plat_font_linux.c.
#include "plat_linux.h"
#include <dlfcn.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <unistd.h>

#include <SDL3/SDL_clipboard.h>

// ---- this program
uintptr_t plat_exe_base(void) {
    Dl_info i;
    return dladdr((void *)plat_exe_base, &i) ? (uintptr_t)i.dli_fbase : 0;
}

int plat_module_of(uintptr_t addr, char *name, size_t cap, uintptr_t *base) {
    Dl_info i;
    if (!dladdr((void *)addr, &i) || !i.dli_fname) return 0;
    const char *slash = strrchr(i.dli_fname, '/');
    *base = (uintptr_t)i.dli_fbase;
    return (size_t)snprintf(name, cap, "%s", slash ? slash + 1 : i.dli_fname) < cap;
}

static int link_target(const char *path, char *out, size_t cap) {
    ssize_t n = readlink(path, out, cap);   // without a 0 at its end
    if (n <= 0 || (size_t)n >= cap) return 0;
    out[n] = 0;
    return 1;
}
int plat_exe_path(char *out, size_t cap) { return link_target("/proc/self/exe", out, cap); }

int plat_stderr_path(char *out, size_t cap) {
    struct stat st;
    return !fstat(STDERR_FILENO, &st) && S_ISREG(st.st_mode) && link_target("/proc/self/fd/2", out, cap);
}

// wchar_t is a whole character here. The C library converts only in a language it has been set to, which nobody does.
int plat_exe_dir_wide(wchar_t *out, size_t cap) {
    char path[PLAT_PATH_MAX];
    char *cut = plat_exe_path(path, sizeof path) ? strrchr(path, '/') : NULL;
    if (!cut) return 0;
    cut[1] = 0;
    size_t n = 0;
    for (const unsigned char *p = (const unsigned char *)path; *p; n++) {
        int bytes = *p < 0x80 ? 1 : *p >> 5 == 6 ? 2 : *p >> 4 == 14 ? 3 : *p >> 3 == 30 ? 4 : 0;   // from the high bits of the first
        if (!bytes || n + 1 >= cap) return 0;
        uint32_t c = bytes == 1 ? *p : *p & (0xffu >> (bytes + 1));
        for (p++; --bytes; p++) {
            if (*p >> 6 != 2) return 0;
            c = c << 6 | (*p & 63);
        }
        out[n] = (wchar_t)c;
    }
    out[n] = 0;
    return 1;
}

size_t plat_getenv(const char *name, char *out, size_t cap) {
    const char *v = getenv(name);
    size_t n = v ? strlen(v) : 0;
    if (!n || n >= cap) return 0;
    memcpy(out, v, n + 1);
    return n;
}
int plat_setenv(const char *name, const char *value) { return !(value ? setenv(name, value, 1) : unsetenv(name)); }

int plat_random(void *out, size_t n) {
    for (char *p = out; n;) {
        ssize_t got = getrandom(p, n, 0);
        if (got < 0 && errno != EINTR) return 0;
        if (got > 0) p += got, n -= (size_t)got;
    }
    return 1;
}

int plat_linux_read_number(const char *path, uint64_t *value) {
    char text[32];
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    ssize_t n = fd < 0 ? 0 : read(fd, text, sizeof text - 1);
    if (fd >= 0) close(fd);
    if (n <= 0) return 0;
    text[n] = 0;
    char *end;
    uint64_t v = strtoull(text, &end, 10);
    if (end == text) return 0;
    *value = v;
    return 1;
}

// ---- the system
int plat_is_wine(void) { return 0; }

int plat_os_version(char *out, size_t cap) {   // "SteamOS (Linux 6.16.12-valve)"
    char line[256], name[128] = "Linux";
    FILE *f = fopen("/etc/os-release", "re");
    while (f && fgets(line, sizeof line, f))
        if (sscanf(line, "PRETTY_NAME=%*1[\"]%127[^\"\n]", name) == 1 || sscanf(line, "PRETTY_NAME=%127[^\"\n]", name) == 1) break;
    if (f) fclose(f);
    struct utsname kernel;
    int n = uname(&kernel) ? snprintf(out, cap, "%s", name) : snprintf(out, cap, "%s (Linux %s)", name, kernel.release);
    return (size_t)n < cap;
}

int plat_screen_size(int *w, int *h) {   // nobody knows before there is a window; the Steam Deck has its own settings (cfg_device.c)
    (void)w, (void)h;
    return 0;
}

// "ru_RU.UTF-8" is "ru-RU" as a tag. The first of the variables that is set decides; C and POSIX stand for no language.
static void language_of(char *tag, size_t room, const char *second) {
    const char *names[] = {"LC_ALL", second, "LANG"}, *v = "";
    for (int i = 0; i < 3 && !*v; i++)
        if (!(v = getenv(names[i]))) v = "";
    size_t n = strcspn(v, ".@");
    if (n >= room || (n == 1 && *v == 'C') || (n == 5 && !strncmp(v, "POSIX", 5))) n = 0;
    for (size_t i = 0; i < n; i++) tag[i] = v[i] == '_' ? '-' : v[i];
    tag[n] = 0;
}
static char ui_language[32], user_locale[32];
static void ask_languages(void *unused) {
    (void)unused;
    language_of(ui_language, sizeof ui_language, "LC_MESSAGES");
    language_of(user_locale, sizeof user_locale, "LC_TIME");
}
static const char *language(const char *which) {
    static PlatOnce once = PLAT_ONCE_INIT;
    plat_once(&once, ask_languages, NULL);
    return which;
}
const char *plat_ui_language(void) { return language(ui_language); }
const char *plat_user_locale(void) { return language(user_locale); }

// ---- the desktop
int plat_clipboard_set(const char *utf8) { return SDL_SetClipboardText(utf8); }

static int open_apart(const char *what) { return plat_linux_start_apart("xdg-open", (char *[]){"xdg-open", (char *)what, NULL}, NULL); }
int plat_open_folder(const char *path) { return plat_dir_exists(path) && open_apart(path); }
int plat_open_url(const char *url) { return !strncmp(url, "https://", 8) && open_apart(url); }   // it would also open a file named here

// ---- libraries
void *plat_lib_open(const char *name) { return dlopen(name, RTLD_NOW | RTLD_LOCAL); }
void *plat_lib_sym(void *lib, const char *name) { return lib ? dlsym(lib, name) : NULL; }
void plat_lib_error(char *out, size_t cap) {
    const char *why = dlerror();
    snprintf(out, cap, "%s", why ? why : "unknown error");
}
int plat_ngx_core_path(char *out, size_t cap) { return (size_t)snprintf(out, cap, "libnvidia-ngx.so.1") < cap; }   // the loader knows where
