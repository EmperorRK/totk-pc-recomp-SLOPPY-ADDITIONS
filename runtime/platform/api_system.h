// What the system knows and offers: settings, the desktop, libraries, how busy the machine is (plat_system_*.c,
// plat_font_linux.c, plat_load_*.c). Texts are UTF-8. Functions that fill in out return 0 when they cannot.
#pragma once
#include <stddef.h>
#include <stdint.h>

// ---- this program's file
int plat_exe_path(char *out, size_t cap);
int plat_exe_dir_wide(wchar_t *out, size_t cap);    // its folder with a slash at the end, in the text NVIDIA's NGX wants
uintptr_t plat_exe_base(void);                      // where it lies in memory
int plat_module_of(uintptr_t addr, char *name, size_t cap, uintptr_t *base);   // the program or library whose code addr is: file name and start
int plat_stderr_path(char *out, size_t cap);        // the file our error output goes to; 0 also when that is no file

// ---- environment variables
size_t plat_getenv(const char *name, char *out, size_t cap);   // its length; 0: not set, empty, or no room for it
int plat_setenv(const char *name, const char *value);          // for us and the programs we start; NULL removes it. 1: done

int plat_random(void *out, size_t n);               // bytes nobody can guess; 1: done

// ---- the system and its user
int plat_os_version(char *out, size_t cap);         // "Windows 10.0.26100.1234", "SteamOS (Linux 6.16.12)"
int plat_is_wine(void);                             // 1: the Windows program, on Wine
int plat_screen_size(int *w, int *h);               // the main monitor's pixels; 0: unknown, always on Linux
const char *plat_ui_language(void);                 // of menus, and of dates and numbers: "en-US", "" for unknown
const char *plat_user_locale(void);
// A font file with the letters of a language that the menu's own font lacks: "ja", "ko", "zh-Hans" or "zh-Hant". On Linux
// TOTK_MENU_FONT names one that goes before all others.
int plat_font_path(const char *lang, char *out, size_t cap);

// ---- the desktop. 1: done, or for the opens: asked for
int plat_clipboard_set(const char *utf8);
int plat_open_folder(const char *path);             // in the file manager
int plat_open_url(const char *url);                 // in the browser; https:// only

// ---- libraries that may be missing. A bare name is looked for among the system's own only, never beside us.
void *plat_lib_open(const char *name);              // NULL: missing
void *plat_lib_sym(void *lib, const char *name);
void plat_lib_error(char *out, size_t cap);         // why the caller's last open failed, for the log
int plat_ngx_core_path(char *out, size_t cap);      // what to open for NVIDIA's NGX; 0: no such driver

// ---- how busy the machine is, for the overlay. A call may take milliseconds. -1 stands for unknown.
typedef struct PlatLoad PlatLoad;
// For one GPU: gpu_luid is Vulkan's deviceLUID (8 bytes; NULL: any), which Windows goes by, pci_bus (-1: any) what Linux
// goes by. With any, it is the busiest GPU on Windows and the one that uses the most memory on Linux.
PlatLoad *plat_load_open(const uint8_t *gpu_luid, int pci_bus);
void plat_load_close(PlatLoad *l);
void plat_cpu_load(PlatLoad *l, float *total_pct, float *proc_pct, float *temp_c);   // % of all processors since the last call, ours of it, °C
void plat_gpu_load(PlatLoad *l, float *load_pct, float *vram_used_mb);               // its busiest part in %, memory in use
