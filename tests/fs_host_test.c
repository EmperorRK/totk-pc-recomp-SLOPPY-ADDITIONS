// The guest's file calls (runtime/fs_host.c, built whole into this file) on a profile folder of the test's own, with
// flushes that can be made to fail. The rest of the game is stood in for below. No game files.
#include "platform/platform.h"

static int flushes, flush_fails_at = -1;   // the count of flushes, and the one that fails
static int test_fsync(PlatFile *f) { return flushes++ != flush_fails_at && plat_file_fsync(f); }
#define plat_file_fsync test_fsync
#include "fs_host.c"
#undef plat_file_fsync
#undef CHECK
#include "files_test.h"

#include <stdarg.h>

static RtConfig config;
const RtConfig *rt_config(void) { return &config; }
const int rt_game_version = 143;
unsigned rt_trace;
void rt_log(const char *f, ...) { (void)f; }
void rt_logf(const char *f, ...) { (void)f; }
void rt_fatal(const char *f, ...) {
    va_list a;
    va_start(a, f), vprintf(f, a), va_end(a);
    printf("\n"), fflush(stdout);
    _Exit(9);
}
const char *cfg_get(const char *k) { return (void)k, NULL; }
int cfg_int(const char *k) { return (void)k, 3; }
void cfg_set(const char *k, const char *v) { (void)k, (void)v; }
void account_uid(uint64_t uid[2]) { uid[0] = 1, uid[1] = 2; }
void fs_init(void) {}
void fs_trace(const char *w, const char *p) { (void)w, (void)p; }
int romfs_owns(const char *p) { return p && !strncmp(p, "content:", 8); }
int romfs_handle(uint64_t h) { return (void)h, 0; }
uint32_t romfs_open(uint64_t *o, const char *p, int m) { return (void)o, (void)p, (void)m, FS_R_PATH_NOT_FOUND; }
uint32_t romfs_read(uint64_t *o, uint64_t h, int64_t at, void *b, uint64_t n) { return (void)o, (void)h, (void)at, (void)b, (void)n, FS_R_INVALID; }
uint32_t romfs_size(int64_t *o, uint64_t h) { return (void)o, (void)h, FS_R_INVALID; }
void romfs_close(uint64_t h) { (void)h; }
uint32_t romfs_entry_type(int *o, const char *p) { return (void)o, (void)p, FS_R_PATH_NOT_FOUND; }
uint32_t romfs_list(const char *p, int (*cb)(const char *, int, uint64_t, void *), void *c) { return (void)p, (void)cb, (void)c, FS_R_PATH_NOT_FOUND; }
int romfs_unmount(const char *n) { return (void)n, 0; }
void romfs_crash_report(void) {}
const char *romfs_handle_name(uint64_t h) { return (void)h, NULL; }
uint64_t romfs_file_count(void) { return 0; }
const char *romfs_entry(uint64_t i, uint64_t *o, uint64_t *s) { return (void)i, (void)o, (void)s, NULL; }
const char *romfs_image_path(void) { return ""; }
size_t romfs_overlay_count(void) { return 0; }
const char *romfs_overlay(size_t k, const char **f, uint64_t *s, int *a) { return (void)k, (void)f, (void)s, (void)a, NULL; }
GuestFn hostfn_override(const char *n) { return (void)n, NULL; }
uint64_t hostfn_register(const char *n, GuestFn f) { return (void)n, (void)f, 0; }
uint64_t rt_call(Cpu *c, uint64_t f, int n, ...) { return (void)c, (void)f, (void)n, 0; }
const char *ldr_label(uint64_t a, int *p) { return (void)a, (void)p, ""; }
int ldr_plugin_count(void) { return 0; }
void mem_heap_commit(uintptr_t p, size_t n) { (void)p, (void)n; }
void mem_thaw(uintptr_t p, size_t n) { (void)p, (void)n; }
void *mem_kernel_alloc(uint64_t n, uint64_t a) { return (void)n, (void)a, NULL; }
void mem_kernel_free(void *p, uint64_t n) { (void)p, (void)n; }
uint64_t plugins_import_caller(void) { return 0; }
void vk_pad_photo_kept(const char *p) { (void)p; }

static uint64_t opened(const char *path, int mode) {
    uint64_t h = 0;
    uint32_t r = open_file(&h, path, mode);
    CHECK(!r, "open %s: %x", path, r);
    return h;
}

// Every way to ask for a flush reports one that failed, and a call that asks for none does none.
static void failed_flushes(void) {
    const int32_t flush = 1, plain = 0;
    CHECK(!mount_temp("temp") && !create_file("temp:/a", 16) && !create_file("temp:/b", 16) && !create_file("temp:/c", 16), "files");
    uint64_t a = opened("temp:/a", FS_OPEN_WRITE), b = opened("temp:/b", FS_OPEN_READ), c = opened("temp:/c", FS_OPEN_WRITE);
    flushes = 0;
    CHECK(!write_file(a, 0, "data", 4, NULL) && !write_file(a, 0, "data", 4, &plain) && !flush_file(b) && !flushes, "no flush asked for");
    CHECK(!write_file(a, 0, "data", 4, &flush) && !flush_file(a) && !commit("temp") && flushes == 4, "%d flushes", flushes);
    flushes = 0, flush_fails_at = 0;
    CHECK(write_file(a, 0, "data", 4, &flush) && flushes == 1, "a flushed write");
    flushes = 0;
    CHECK(flush_file(a) && flushes == 1, "FlushFile");
    for (int k = 0; k < 2; k++) {
        flushes = 0, flush_fails_at = k;
        CHECK(commit("temp") && flushes == 2, "Commit flushes both files when file %d fails", k);
    }
    flush_fails_at = -1;
    CHECK(commit("missing") == FS_R_PATH_NOT_FOUND && flush_file(FILE_BASE + NFILES) == FS_R_INVALID_ARGUMENT, "nothing to flush");
    close_file(a), close_file(b), close_file(c);
    CHECK(flush_file(a) == FS_R_INVALID_ARGUMENT, "a closed file");
    flushes = 0;
    CHECK(!commit("temp") && !flushes, "Commit leaves closed files alone");
}

int main(void) {
    static char here[1000];
    CHECK(plat_exe_path(here, sizeof here), "the test's folder");
    char *end = plat_last_sep(here);
    strcpy(end ? end + 1 : here, "fs_host_profile");
    config.profile = here;
    failed_flushes();
    return t_result("the guest's file calls");
}
