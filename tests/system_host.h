// A host for the tests of the system services (runtime/sys_*.c): settings, files, clocks, kernel events and the amiibo
// reader, all set by the test. HOST_OVERRIDE collects the module's functions, so a test calls them by the game's names.
// Include it before the module; one source file of a program has it.
#pragma once
#include <time.h>

#include "amiibo.h"
#include "cfg.h"
#include "ov.h"
#include "platform/platform.h"
#include "services_check.h"

// ---- the module's functions
static struct { const char *symbol; GuestFn fn; } services[128];
static int service_count;
void add_service(const char *symbol, GuestFn fn) { services[service_count].symbol = symbol; services[service_count++].fn = fn; }
#undef HOST_OVERRIDE
#undef HOST_OBSERVER
#define HOST_OVERRIDE(symbol, fn) __attribute__((constructor)) static void RT_CAT(add_, __COUNTER__)(void) { add_service(symbol, fn); } struct RT_CAT(unused_, __LINE__)
#define HOST_OBSERVER HOST_OVERRIDE
static Cpu cpu;
static uint64_t call_with(const char *symbol, int n, const uint64_t *x) {
    for (int i = 0; i < service_count; i++)
        if (!strcmp(services[i].symbol, symbol)) {
            for (int k = 0; k < 8; k++) cpu.x[k] = k < n ? x[k] : 0xdead0000 + k;   // what is not passed is anything
            services[i].fn(&cpu);
            return cpu.x[0];
        }
    printf("no service %s\n", symbol);
    exit(1);
}
#define CALL(symbol, ...) ({ const uint64_t x_[] = {__VA_ARGS__}; call_with(symbol, sizeof x_ / sizeof *x_, x_); })
#define AT(p) ((uint64_t)(uintptr_t)(p))

// ---- settings
static struct { const char *name, *value; } settings[8];
static void set(const char *name, const char *value) {   // NULL: not set
    int i = 0;
    while (settings[i].name && strcmp(settings[i].name, name)) i++;
    settings[i].name = name;
    settings[i].value = value;
}
const char *cfg_get(const char *name) {
    for (int i = 0; i < 8 && settings[i].name; i++)
        if (!strcmp(settings[i].name, name)) return settings[i].value;
    return NULL;
}
const char *cfg_value(const char *name) {
    const char *v = cfg_get(name);
    return v && *v ? v : !strcmp(name, "TOTK_OPERATION_MODE") ? "docked" : !strcmp(name, "TOTK_ASSUME_FOCUS") ? "1" : "";
}
#ifndef GAME_VERSION
#define GAME_VERSION 121
#endif
const int rt_game_version = GAME_VERSION;
static int game_version = GAME_VERSION;          // what a module included as text sees
#define rt_game_version game_version
static RtConfig config = {.profile = "C:/game/profile", .romfs = "C:/dump/romfs"};
const RtConfig *rt_config(void) { return &config; }
static const char *exe_path = "C:\\game\\totk.exe", *locale_name = "en-US";
int plat_exe_path(char *out, size_t n) { return exe_path ? snprintf(out, n, "%s", exe_path) : 0; }
const char *plat_user_locale(void) { return locale_name; }

// ---- files. A size of -1 is a file that cannot be read.
static struct { char path[256]; uint8_t data[4096]; int64_t size; } files[8];
static int disk_full, folders_fail;
static char folder_made[256];
static int file_at(const char *path) {
    for (int i = 0; i < 8; i++)
        if (!strcmp(files[i].path, path)) return i;
    return -1;
}
static void put_file(const char *path, const void *data, int64_t size) {
    int i = file_at(path);
    if (i < 0) i = file_at("");
    snprintf(files[i].path, sizeof files[i].path, "%s", path);
    if (size > 0) memcpy(files[i].data, data, (size_t)size);
    files[i].size = size;
}
int plat_file_exists(const char *path) { return file_at(path) >= 0; }
int64_t plat_file_size(const char *path) { return file_at(path) >= 0 ? files[file_at(path)].size : -1; }
uint8_t *plat_file_read(const char *path, uint64_t *size) {
    const int i = file_at(path);
    if (i < 0 || files[i].size < 0) return NULL;
    uint8_t *p = malloc((size_t)files[i].size + 1);
    memcpy(p, files[i].data, (size_t)files[i].size);
    if (size) *size = (uint64_t)files[i].size;
    return p;
}
int plat_file_write_atomic(const char *path, const void *data, size_t n) {
    if (!disk_full) put_file(path, data, (int64_t)n);
    return !disk_full;
}
void plat_file_mkdir_p(const char *path) { if (!folders_fail) snprintf(folder_made, sizeof folder_made, "%s", path); }
int plat_dir_exists(const char *path) { return !strcmp(folder_made, path); }

// ---- time. The zone: so many seconds west of UTC, an hour less from April to September when it has summer time.
static uint64_t now_ns = 5000000000ull, ticks;
static int64_t now_unix = 1700000000;
static long zone_seconds_west;
static int zone_has_summer;
uint64_t plat_now_ns(void) { return now_ns; }
uint64_t rt_ticks(void) { return ticks; }
time_t fake_time(time_t *out) { if (out) *out = now_unix; return now_unix; }
#define time(out) fake_time(out)
long plat_tz_west(void) { return zone_seconds_west; }
static int utc_parts(int64_t t, struct tm *out) {
    const time_t at = t;
#ifdef _WIN32
    return !gmtime_s(out, &at);
#else
    return t >= 0 && gmtime_r(&at, out) != NULL;
#endif
}
int plat_localtime(int64_t t, struct tm *out) {
    struct tm utc;
    if (t < 0 || !utc_parts(t, &utc)) return 0;
    const int summer = zone_has_summer && utc.tm_mon >= 3 && utc.tm_mon <= 8;
    const int ok = utc_parts(t - zone_seconds_west + summer * 3600, out);
    out->tm_isdst = summer;
    return ok;
}

// ---- random numbers: `random_zeros` answers are all zero, then come others
static int random_fails, random_zeros;
int plat_random(void *out, size_t n) {
    for (size_t i = 0; i < n; i++) ((uint8_t *)out)[i] = random_zeros ? 0 : (uint8_t)(0x5a + 7 * i);
    if (random_zeros) random_zeros--;
    return !random_fails;
}

// ---- locks, for one thread. A wait calls `on_wait`; without one it would never end.
static int locked;
static PlatMutex *held;                          // the lock taken last, which a stopped call leaves behind
static void (*on_wait)(void);
void plat_mutex_lock(PlatMutex *m) { if (m->p) rt_fatal("locked twice"); m->p = held = m; locked++; }
void plat_mutex_unlock(PlatMutex *m) { if (!m->p) rt_fatal("not locked"); m->p = NULL; locked--; }
void plat_mutex_lock_shared(PlatMutex *m) { plat_mutex_lock(m); }
void plat_mutex_unlock_shared(PlatMutex *m) { plat_mutex_unlock(m); }
void plat_cond_broadcast(PlatCond *c) { (void)c; }
void plat_cond_wait(PlatCond *c, PlatMutex *m) {
    (void)c;
    if (!on_wait) rt_fatal("waits for ever");
    plat_mutex_unlock(m);
    on_wait();
    plat_mutex_lock(m);
}
static PlatOnce *last_once;                     // clearing its state lets the module start over
void plat_once(PlatOnce *o, void (*fn)(void *), void *arg) { if (!o->state) { fn(arg); o->state = 1; last_once = o; } }

// ---- the kernel and the start of the game: `happened` tells what the module asked of them
static char happened[2048];
#define HAPPENED(...) snprintf(happened + strlen(happened), sizeof happened - strlen(happened), __VA_ARGS__)
static void unlock_after_fatal(void) { if (held) held->p = NULL; locked = 0; }
static int did(const char *what) {   // `happened` is exactly this, and is forgotten
    const int same = !strcmp(happened, what);
    if (!same) printf("  happened: \"%s\"\n", happened);
    happened[0] = 0;
    return same;
}
int kern_core_away(void) { HAPPENED("away "); return 7; }
void kern_core_back(int *away) { HAPPENED("back%d ", *away); }
void kern_bind_system_event(Cpu *c, uint64_t e, int clears) { (void)c; HAPPENED("bind%llu,%d ", (unsigned long long)e, clears); }
void kern_signal_system_event(uint64_t e) { HAPPENED("signal%llu ", (unsigned long long)e); }
int kern_signal_bound_system_event(uint64_t e) { HAPPENED("bound%llu ", (unsigned long long)e); return 1; }
void rt_boot_event(const char *what, Cpu *c, const char *detail) { (void)c; HAPPENED("%s,%s ", what, detail); }
const char *ldr_describe(uint64_t a, char *text, int n) { snprintf(text, (size_t)n, "main+%#llx", (unsigned long long)a); return text; }
void *mem_kernel_alloc(uint64_t n, uint64_t align) { (void)align; return calloc(1, n); }
static uint64_t original_result, original_out;
uint64_t rt_original(Cpu *c) {
    HAPPENED("original%llu ", (unsigned long long)c->x[1]);
    if (original_out) *(uint64_t *)(uintptr_t)c->x[0] = original_out;
    return c->x[0] = original_result;
}

// ---- the amiibo reader
static struct { bool reader, tag, mounted; void (*placed)(void), (*removed)(void); } amiibo;
bool amiibo_is_device_present(void) { return amiibo.reader; }
bool amiibo_has_tag(void) { return amiibo.tag; }
bool amiibo_is_mounted(void) { return amiibo.mounted; }
bool amiibo_mount(void) { HAPPENED("mount "); return true; }
void amiibo_unmount(void) { HAPPENED("unmount "); }
void amiibo_start_detection(void) { HAPPENED("start "); }
void amiibo_stop_detection(void) { HAPPENED("stop "); }
AmiiboDeviceState amiibo_get_device_state(void) { return AMIIBO_DEV_STATE_TAG_REMOVED; }
void amiibo_set_event_callbacks(void (*placed)(void), void (*removed)(void)) { amiibo.placed = placed; amiibo.removed = removed; }
void amiibo_get_tag_info(void *out) { memset(out, 0x11, 0x58); }
void amiibo_get_model_info(void *out) { memset(out, 0x22, 0x40); }
