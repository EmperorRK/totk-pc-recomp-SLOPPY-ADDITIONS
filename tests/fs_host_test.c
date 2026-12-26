// The nn::fs calls (runtime/fs_host.c, built into this file), each found by the name the game imports and given its
// arguments in registers, on a profile folder of the test's own. The RomFS is three made-up files. Expected results are
// the console's. No game files.
#include "platform/platform.h"

static int flushes, flush_fails_at = -1;   // the count of flushes, and the one that fails
static int test_fsync(PlatFile *f) { return flushes++ != flush_fails_at && plat_file_fsync(f); }
#define plat_file_fsync test_fsync
#include "save_live.h"
static int changes, writers;   // what the save is told
static void test_change(SaveChange *c) { changes++, save_live_change(c); }
static void test_writing(int n) { writers += n, save_live_writing(n); }
#define save_live_change test_change
#define save_live_writing test_writing
#include "fs_host.c"
#undef plat_file_fsync
#undef save_live_change
#undef save_live_writing
#undef CALL
#undef P
#undef X
#undef OPEN
#undef PATH
#undef HANDLE
#define T_HOST
#include "files_test.h"

// ---- the rest of the game
static RtConfig config;
const RtConfig *rt_config(void) { return &config; }
const int rt_game_version = 143;
unsigned rt_trace;
int cfg_int(const char *k) { return (void)k, 3; }
void account_uid(uint64_t uid[2]) { uid[0] = 1, uid[1] = 2; }
static int started;
void fs_init(void) { started++; }
static char traced[300];
void fs_trace(const char *w, const char *p) { snprintf(traced, sizeof traced, "%s %s", w, p ? p : "(null)"); }
static size_t thawed, committed;
void mem_thaw(uintptr_t p, size_t n) { (void)p, thawed = n; }
void mem_heap_commit(uintptr_t p, size_t n) { (void)p, committed = n; }
static char photo[100];
void vk_pad_photo_kept(const char *p) { snprintf(photo, sizeof photo, "%s", p); }

static const char *const rom_name[] = {"a/b.bin", "a/c/d.bin", "e.bin"}, rom_bytes[] = "0123456789";
static int rom_open;
int romfs_handle(uint64_t h) { return h >> 32 == 1; }
uint32_t romfs_open(uint64_t *o, const char *name) {
    for (int i = 0; i < 3; i++) if (!strcmp(rom_name[i], name)) return *o = ROMFS_HANDLE_BASE + (unsigned)i, rom_open++, 0;
    return FS_R_PATH_NOT_FOUND;
}
uint32_t romfs_read(uint64_t *o, uint64_t h, int64_t at, void *b, uint64_t n) { return (void)h, *o = n < 10 - (uint64_t)at ? n : 10 - (uint64_t)at, memcpy(b, rom_bytes + at, *o), 0; }
uint32_t romfs_size(int64_t *o, uint64_t h) { return (void)h, *o = 10, 0; }
void romfs_close(uint64_t h) { (void)h, rom_open--; }
int romfs_type(const char *name) {
    size_t n = strlen(name);
    for (int i = 0; i < 3; i++) if (!strncmp(rom_name[i], name, n) && (!n || !rom_name[i][n] || rom_name[i][n] == '/')) return n && !rom_name[i][n] ? FS_ENTRY_FILE : FS_ENTRY_DIRECTORY;
    return -1;
}
int romfs_list(const char *folder, int (*cb)(const char *, int, uint64_t, void *), void *c) {
    if (strcmp(folder, "a")) return 0;
    cb("c", PLAT_FS_DIR, 0, c), cb("b.bin", PLAT_FS_FILE, 10, c);
    return 1;
}
static char failed[400];   // the last call that was noted
static int noted;
void fs_failed(const Cpu *c, const char *call, const char *path, uint32_t r, int open) { (void)c, noted++, snprintf(failed, sizeof failed, "%s %s %x%s", call, path ? path : "(null)", r, open ? " open" : ""); }
void fs_failed_handle(const Cpu *c, const char *call, uint64_t h, uint32_t r) { (void)c, noted++, snprintf(failed, sizeof failed, "%s %llx %x", call, (unsigned long long)h, r); }

// ---- calls
#ifdef _WIN32
__attribute__((section(".ovr$a"), used)) static const RtHostEntry first_call[1];
__attribute__((section(".ovr$z"), used)) static const RtHostEntry last_call[1];
#else
extern const RtHostEntry first_call[] __asm__("__start_totk_ovr"), last_call[] __asm__("__stop_totk_ovr");
#endif
static uint64_t call(const char *symbol, const uint64_t a[6]) {
    static Cpu *c;
    if (!c) c = plat_aligned_alloc((sizeof *c + 63) & ~(size_t)63, 64), memset(c, 0, sizeof *c);
    for (const RtHostEntry *volatile e = first_call; e < last_call; e++) {
        if (!e->name || strcmp(e->name, symbol)) continue;
        for (int i = 0; i < 6; i++) c->x[i] = a[i];
        e->fn(c);
        return c->x[0];
    }
    return CHECK(0, "no call %s", symbol), ~0ull;
}
#define A(p) ((uint64_t)(uintptr_t)(p))
#define FS(symbol, ...) call("_ZN2nn2fs" symbol, (const uint64_t[6]){__VA_ARGS__})
#define R(symbol, ...) ((uint32_t)FS(symbol, __VA_ARGS__))
static uint32_t c_open(uint64_t *h, const char *p, int m) { return R("8OpenFileEPNS0_10FileHandleEPKci", A(h), A(p), (uint64_t)m); }
static void c_close(uint64_t h) { FS("9CloseFileENS0_10FileHandleE", h); }
static uint32_t c_create(const char *p, int64_t n) { return R("10CreateFileEPKcl", A(p), (uint64_t)n); }
static uint32_t c_write(uint64_t h, int64_t at, const void *b, uint64_t n, const int32_t *o) { return R("9WriteFileENS0_10FileHandleElPKvmRKNS0_11WriteOptionE", h, (uint64_t)at, A(b), n, A(o)); }
static uint32_t c_read(uint64_t *got, uint64_t h, int64_t at, void *b, uint64_t n) { return R("8ReadFileEPmNS0_10FileHandleElPvm", A(got), h, (uint64_t)at, A(b), n); }
static uint32_t c_exact(uint64_t h, int64_t at, void *b, uint64_t n) { return R("8ReadFileENS0_10FileHandleElPvm", h, (uint64_t)at, A(b), n); }
static uint32_t c_flush(uint64_t h) { return R("9FlushFileENS0_10FileHandleE", h); }
static uint32_t c_commit(const char *m) { return R("6CommitEPKc", A(m)); }
static uint32_t c_mkdir(const char *p) { return R("15CreateDirectoryEPKc", A(p)); }
static uint32_t c_rmdir(const char *p) { return R("15DeleteDirectoryEPKc", A(p)); }
static uint32_t c_rmtree(const char *p) { return R("26DeleteDirectoryRecursivelyEPKc", A(p)); }
static uint32_t c_clean(const char *p) { return R("25CleanDirectoryRecursivelyEPKc", A(p)); }
static uint32_t c_delete(const char *p) { return R("10DeleteFileEPKc", A(p)); }
static uint32_t c_rename(const char *a, const char *b) { return R("10RenameFileEPKcS2_", A(a), A(b)); }
static uint32_t c_rendir(const char *a, const char *b) { return R("15RenameDirectoryEPKcS2_", A(a), A(b)); }
static uint32_t c_opendir(uint64_t *d, const char *p, int m) { return R("13OpenDirectoryEPNS0_15DirectoryHandleEPKci", A(d), A(p), (uint32_t)m); }
static uint32_t c_readdir(int64_t *n, DirectoryEntry *e, uint64_t d, int64_t max) { return R("13ReadDirectoryEPlPNS0_14DirectoryEntryENS0_15DirectoryHandleEl", A(n), A(e), d, (uint64_t)max); }
static uint32_t c_count(int64_t *n, uint64_t d) { return R("22GetDirectoryEntryCountEPlNS0_15DirectoryHandleE", A(n), d); }
static void c_closedir(uint64_t d) { FS("14CloseDirectoryENS0_15DirectoryHandleE", d); }
static void c_unmount(const char *m) { FS("7UnmountEPKc", A(m)); }
static int c_type(const char *p) {   // -1 not there
    int32_t t = -7;
    uint32_t r = R("12GetEntryTypeEPNS0_18DirectoryEntryTypeEPKc", A(&t), A(p));
    CHECK(r ? r == FS_R_PATH_NOT_FOUND && t == -7 : t == 0 || t == 1, "type of %s: %x %d", p, r, t);
    return r ? -1 : t;
}
static const uint64_t me[2] = {1, 2}, other[2] = {1, 3};
static uint32_t c_save(const char *m) { return R("13MountSaveDataEPKcRKNS_7account3UidE", A(m), A(me)); }
static uint64_t opened(const char *path, int mode) {
    uint64_t h = 0;
    uint32_t r = c_open(&h, path, mode);
    CHECK(!r, "open %s: %x", path, r);
    return h;
}
static void put(const char *path, const char *text) {   // a file with this text
    uint32_t r = R("24CreateAndWriteFileAtOnceEPKcPKvm", A(path), A(text), strlen(text));
    CHECK(!r, "write %s: %x", path, r);
}
static int holds(const char *path, const char *text) {
    char b[100] = "";
    return !R("14ReadFileAtOnceEPKcPvm", A(path), A(b), strlen(text)) && !strcmp(b, text);
}
static int is_noted(const char *line) { return !strcmp(failed, line); }

// ---- mounts
static void mounts(void) {
    uint64_t n = 5;
    uint8_t is = 7;
    FS("24InitializeForApplicationEv", 0);
    CHECK(started == 1, "started");
    FS("26SetPriorityOnCurrentThreadENS0_8PriorityE", 1);
    CHECK(!R("22QueryMountRomCacheSizeEPm", A(&n)) && !n && R("22QueryMountRomCacheSizeEPm", 0) == FS_R_INVALID, "the cache size");
    CHECK(!R("8MountRomEPKcPvm", A("content"), 0, 0) && !R("8MountRomEPKc", A("content")) && !R("8MountRomEPKc", A("rom2")), "MountRom");
    CHECK(R("8MountRomEPKc", A("../x")) == FS_R_INVALID && is_noted("MountRom ../x e402"), "%s", failed);
    CHECK(R("13MountSaveDataEPKcRKNS_7account3UidE", A("save"), A(other)) == FS_R_TARGET_NOT_FOUND && is_noted("MountSaveData save 7d402"), "%s", failed);
    CHECK(R("13MountSaveDataEPKcRKNS_7account3UidE", A("save"), 0) == FS_R_TARGET_NOT_FOUND, "nobody's save");
    CHECK(!c_save("save") && c_save("save") == FS_R_ALREADY_EXISTS && c_save("content") == FS_R_ALREADY_EXISTS && c_save("") == FS_R_INVALID_ARGUMENT, "MountSaveData");
    CHECK(!R("21MountSaveDataReadOnlyEPKcNS_13ApplicationIdERKNS_7account3UidE", A("ro"), TOTK_APPLICATION_ID, A(me)) &&
          R("21MountSaveDataReadOnlyEPKcNS_13ApplicationIdERKNS_7account3UidE", A("ro2"), TOTK_APPLICATION_ID + 1, A(me)) == FS_R_TARGET_NOT_FOUND, "read only");
    CHECK(R("18IsSaveDataExistingENS_13ApplicationIdERKNS_7account3UidE", TOTK_APPLICATION_ID, A(me)) == 1 && !R("18IsSaveDataExistingENS_13ApplicationIdERKNS_7account3UidE", TOTK_APPLICATION_ID + 1, A(me)) &&
          R("18IsSaveDataExistingERKNS_7account3UidE", A(me)) == 1 && !R("18IsSaveDataExistingERKNS_7account3UidE", A(other)), "IsSaveDataExisting");
    CHECK(!R("18IsSaveDataExistingEPbRKNS_7account3UidE", A(&is), A(me)) && is == 1 && !R("18IsSaveDataExistingEPbRKNS_7account3UidE", A(&is), A(other)) && !is &&
          R("18IsSaveDataExistingEPbRKNS_7account3UidE", 0, A(me)) == FS_R_NULLPTR, "with an out");
    CHECK(!R("21MountTemporaryStorageEPKc", A("temp")) && R("21MountTemporaryStorageEPKc", A("temp")) == FS_R_ALREADY_EXISTS && !R("11MountSdCardEPKc", A("sd")) && c_type("sd:/") == FS_ENTRY_DIRECTORY, "temp, sd");
    CHECK(FS("9IsMountedEPKc", A("temp")) == 1 && FS("9IsMountedEPKc", A("content")) == 1 && !FS("9IsMountedEPKc", A("te")) && !FS("9IsMountedEPKc", 0) && !FS("9IsMountedEPKc", A("temp:")), "IsMounted");
    CHECK(FS("13IsPathMountedEPKc", A("temp:x")) == 1 && FS("13IsPathMountedEPKc", A("content:/no")) == 1 && !FS("13IsPathMountedEPKc", A("temp")) && !FS("13IsPathMountedEPKc", A("@Host:/x")) &&
          !FS("13IsPathMountedEPKc", 0) && !FS("13IsPathMountedEPKc", A(":/x")), "IsPathMounted");
    CHECK(!R("21MountTemporaryStorageEPKc", A("@Host")) && !FS("13IsPathMountedEPKc", A("@Host:/x")) && FS("9IsMountedEPKc", A("@Host")) == 1, "a mount called @Host");
    c_unmount("@Host");
    // cache storage
    CacheStorageInfo list[4];
    int32_t count = -1;
    uint64_t l = 0;
    CHECK(R("17MountCacheStorageEPKci", A("cache"), 3) == FS_R_TARGET_NOT_FOUND && !R("18CreateCacheStorageEill", 3, 9, 9) && R("18CreateCacheStorageEill", 3, 9, 9) == FS_R_ALREADY_EXISTS &&
          R("18CreateCacheStorageEill", (uint64_t)-1, 9, 9) == FS_R_INVALID_ARGUMENT && R("18CreateCacheStorageEill", 4, (uint64_t)-1, 9) == FS_R_INVALID_ARGUMENT, "CreateCacheStorage");
    CHECK(!R("17MountCacheStorageEPKci", A("cache"), 3) && R("17MountCacheStorageEPKc", A("c0")) == FS_R_TARGET_NOT_FOUND && !R("18CreateCacheStorageEill", 0, 0, 0) && !R("17MountCacheStorageEPKc", A("c0")), "MountCacheStorage");
    char odd[1100];
    snprintf(odd, sizeof odd, "%s/cache/12x", profile), tree_make(odd);
    snprintf(odd, sizeof odd, "%s/cache/7", profile), plat_file_write(odd, "", 0);
    CHECK(!R("20OpenCacheStorageListEPNS0_22CacheStorageListHandleE", A(&l)) && R("20OpenCacheStorageListEPNS0_22CacheStorageListHandleE", 0) == FS_R_INVALID_ARGUMENT, "a list");
    int found = 0;
    for (int k = 0; k < 3; k++) {
        memset(list, 0xee, sizeof list);
        CHECK(!R("20ReadCacheStorageListEPiPNS0_16CacheStorageInfoENS0_22CacheStorageListHandleEi", A(&count), A(list), l, 1) && count == (k < 2) && list[1].index == (int32_t)0xeeeeeeee, "one at a time: %d", count);
        if (count) found |= 1 << list[0].index, CHECK(!list[0].reserved[0] && !list[0].reserved[27], "zeros");
    }
    CHECK(found == (1 << 3 | 1 << 0), "%x", found);
    CHECK(R("20ReadCacheStorageListEPiPNS0_16CacheStorageInfoENS0_22CacheStorageListHandleEi", A(&count), 0, l, 1) == FS_R_INVALID_ARGUMENT, "nowhere to put it");
    FS("21CloseCacheStorageListENS0_22CacheStorageListHandleE", l);
    c_unmount("c0");
    CHECK(!R("18DeleteCacheStorageEi", 0) && !FS("9IsMountedEPKc", A("c0")), "DeleteCacheStorage");
}

// ---- files, on every mount that can be written to
static void files_on(const char *m) {
    static uint8_t data[70000], back[sizeof data + 9];
    char p[8][64], line[200];
    static const char *const name[] = {"f.bin", "g", "dir", "dir/x", "no/x", "f.bin/", "", "dir2"};
    for (int i = 0; i < 8; i++) snprintf(p[i], sizeof *p, "%s:/%s", m, name[i]);
    for (size_t i = 0; i < sizeof data; i++) data[i] = (uint8_t)(i * 7 + (i >> 8));
    int32_t flush = 1, none = 0;
    int64_t size = -1;
    uint64_t h = 0, g = 0, got = 0;
    CHECK(!c_create(p[0], 0) && c_create(p[0], 0) == FS_R_ALREADY_EXISTS && c_create(p[1], -1) == FS_R_INVALID_ARGUMENT && c_create(p[4], 0) == FS_R_PATH_NOT_FOUND, "%s: CreateFile", m);
    CHECK(!R("10CreateFileEPKcli", A(p[1]), 33, 1) && holds(p[1], "") == 0 && c_type(p[1]) == FS_ENTRY_FILE && !c_delete(p[1]) && c_delete(p[1]) == FS_R_PATH_NOT_FOUND, "%s: with an option", m);
    for (int mode = 0; mode < 16; mode++) {
        uint32_t want = mode & 3 && mode < 8 ? 0 : FS_R_INVALID_ARGUMENT, r = c_open(&h, p[0], mode);
        CHECK(r == want, "%s: open mode %d: %x", m, mode, r);
        if (r) continue;
        CHECK((int)FS("15GetFileOpenModeENS0_10FileHandleE", h) == mode, "mode %d", mode);
        CHECK(c_read(&got, h, 0, back, 1) == (mode & 1 ? 0 : FS_R_OPEN_MODE) && c_write(h, 0, data, 0, NULL) == (mode & 2 ? 0 : FS_R_OPEN_MODE) &&
              R("11SetFileSizeENS0_10FileHandleEl", h, 0) == (mode & 2 ? 0 : FS_R_OPEN_MODE), "%s: what mode %d allows", m, mode);
        c_close(h);
    }
    CHECK(c_open(NULL, p[0], 1) == FS_R_INVALID_ARGUMENT && c_open(&h, p[1], 1) == FS_R_PATH_NOT_FOUND && c_open(&h, p[6], 1) == FS_R_PATH_NOT_FOUND, "%s: no such file", m);
    h = opened(p[0], FS_OPEN_WRITE);
    CHECK(c_write(h, 0, data, 1, &none) == FS_R_APPEND_REQUIRED, "a file that may not grow");
    CHECK(!R("11SetFileSizeENS0_10FileHandleEl", h, 10) && !c_write(h, 3, data, 7, &none) && c_write(h, 4, data, 7, &none) == FS_R_APPEND_REQUIRED && R("11SetFileSizeENS0_10FileHandleEl", h, (uint64_t)-1) == FS_R_INVALID_ARGUMENT, "within its size");
    c_close(h);
    h = opened(p[0], FS_OPEN_READ | FS_OPEN_WRITE | FS_OPEN_APPEND);
    committed = thawed = 0;
    CHECK(!c_write(h, 0, data, 40000, &none) && !c_write(h, 40000, data + 40000, sizeof data - 40000, &flush) && committed == sizeof data - 40000, "WriteFile");
    CHECK(c_write(h, -1, data, 1, NULL) == FS_R_INVALID_ARGUMENT && c_write(h, 0, NULL, 1, NULL) == FS_R_INVALID_ARGUMENT, "impossible writes");
    CHECK(!c_read(&got, h, 0, back, sizeof back) && got == sizeof data && !memcmp(back, data, sizeof data) && thawed == sizeof back, "ReadFile: %llu", (unsigned long long)got);
    CHECK(!R("8ReadFileEPmNS0_10FileHandleElPvmRKNS0_10ReadOptionE", A(&got), h, 5, A(back), 9, A(&none)) && got == 9 && !memcmp(back, data + 5, 9), "at an offset, with an option");
    CHECK(!c_read(&got, h, sizeof data, back, 1) && !got && !c_read(&got, h, sizeof data + 5, back, 1) && !got, "at the end and past it");
    CHECK(c_read(&got, h, -1, back, 1) == FS_R_INVALID_ARGUMENT && c_read(NULL, h, 0, back, 1) == FS_R_INVALID_ARGUMENT && c_read(&got, h, 0, NULL, 1) == FS_R_INVALID_ARGUMENT && !c_read(&got, h, 0, NULL, 0), "impossible reads");
    CHECK(!c_exact(h, 1, back, sizeof data - 1) && !memcmp(back, data + 1, sizeof data - 1) && c_exact(h, 1, back, sizeof data) == FS_R_OUT_OF_RANGE &&
          !R("8ReadFileENS0_10FileHandleElPvmRKNS0_10ReadOptionE", h, 0, A(back), 1, A(&none)), "without a size out");
    CHECK(!R("11GetFileSizeEPlNS0_10FileHandleE", A(&size), h) && size == sizeof data && R("11GetFileSizeEPlNS0_10FileHandleE", 0, h) == FS_R_INVALID_ARGUMENT, "GetFileSize");
    // QueryRange
    memset(back, 0xee, 0x41);
    int zero = !R("10QueryRangeEPNS0_14QueryRangeInfoENS0_10FileHandleEll", A(back), h, 0, 9);
    for (int i = 0; i < 0x40; i++) zero &= !back[i];
    CHECK(zero && back[0x40] == 0xee && !R("10QueryRangeEPNS0_14QueryRangeInfoENS0_10FileHandleEll", A(back), h, sizeof data, 9) && R("10QueryRangeEPNS0_14QueryRangeInfoENS0_10FileHandleEll", A(back), h, sizeof data + 1, 9) == FS_R_OUT_OF_RANGE &&
          R("10QueryRangeEPNS0_14QueryRangeInfoENS0_10FileHandleEll", A(back), h, (uint64_t)-1, 9) == FS_R_INVALID_OFFSET && R("10QueryRangeEPNS0_14QueryRangeInfoENS0_10FileHandleEll", 0, h, 0, 9) == FS_R_NULLPTR, "QueryRange");
    g = opened(p[0], FS_OPEN_READ);
    CHECK(g != h && !c_read(&got, g, 0, back, 9) && got == 9, "a second handle");
    c_close(g), c_close(h);
    CHECK(c_read(&got, h, 0, back, 1) == FS_R_INVALID_ARGUMENT && c_write(h, 0, data, 1, NULL) == FS_R_INVALID_ARGUMENT && R("11GetFileSizeEPlNS0_10FileHandleE", A(&size), h) == FS_R_INVALID_ARGUMENT && !FS("15GetFileOpenModeENS0_10FileHandleE", h) &&
          R("10QueryRangeEPNS0_14QueryRangeInfoENS0_10FileHandleEll", A(back), h, 0, 9) == FS_R_INVALID_ARGUMENT && c_flush(h) == FS_R_INVALID_ARGUMENT, "a closed handle");
    snprintf(line, sizeof line, "FlushFile %llx 2ee202", (unsigned long long)h);
    CHECK(is_noted(line), "%s", failed);
    // names
    CHECK(c_type(p[0]) == FS_ENTRY_FILE && c_type(p[6]) == FS_ENTRY_DIRECTORY && c_type(p[1]) == -1, "types");
    CHECK(!c_mkdir(p[2]) && c_mkdir(p[2]) == FS_R_ALREADY_EXISTS && c_mkdir(p[4]) == FS_R_PATH_NOT_FOUND && c_delete(p[2]) == FS_R_INVALID_ARGUMENT && c_type(p[2]) == FS_ENTRY_DIRECTORY, "CreateDirectory");
    CHECK(!c_rename(p[0], p[3]) && c_type(p[0]) == -1 && c_type(p[3]) == FS_ENTRY_FILE && c_rename(p[0], p[1]) == FS_R_PATH_NOT_FOUND, "RenameFile");
    put(p[1], "g");
    CHECK(c_rename(p[1], p[3]) == FS_R_ALREADY_EXISTS && c_rename(p[0], p[3]) == FS_R_ALREADY_EXISTS && holds(p[1], "g") && c_rename(p[1], "content:/x") == FS_R_INVALID_PATH && c_rename("content:/e.bin", p[1]) == FS_R_INVALID_PATH && c_rename(p[1], "nomount:/x") == FS_R_PATH_NOT_FOUND, "no rename");
    CHECK(c_rename(p[1], strcmp(m, "temp") ? "temp:/x" : "sd:/x") == FS_R_INVALID_PATH && c_type(p[1]) == FS_ENTRY_FILE, "between mounts");
    CHECK(R("24CreateAndWriteFileAtOnceEPKcPKvm", A(p[1]), A("x"), 1) == FS_R_ALREADY_EXISTS && holds(p[1], "g") && R("14ReadFileAtOnceEPKcPvm", A(p[1]), A(back), 2) == FS_R_INVALID_SIZE && R("14ReadFileAtOnceEPKcPvm", A(p[4]), A(back), 1) == FS_R_PATH_NOT_FOUND, "whole files");
    snprintf(line, sizeof line, "ReadFileAtOnce %s 202 open", p[4]);
    CHECK(is_noted(line), "%s", failed);
    // folders
    uint64_t d = 0;
    int64_t n = -1, count = -1;
    static DirectoryEntry e[5];
    CHECK(!c_opendir(&d, p[6], 3) && !c_count(&count, d) && count == 2 && !c_readdir(&n, e, d, 1) && n == 1 && !c_count(&count, d) && count == 2, "a folder: %lld", (long long)count);
    memset(e + 1, 0xee, 4 * sizeof *e);
    CHECK(!c_readdir(&n, e + 1, d, 4) && n == 1 && (uint8_t)e[2].name[0] == 0xee && !e[1].name[768] && !e[1].pad1[0], "the rest");
    int f = e[0].type == FS_ENTRY_FILE ? 0 : 1;
    CHECK(!strcmp(e[f].name, "g") && e[f].size == 1 && e[f].type == FS_ENTRY_FILE && !strcmp(e[!f].name, "dir") && !e[!f].size && e[!f].type == FS_ENTRY_DIRECTORY, "%s %s", e[0].name, e[1].name);
    CHECK(!c_readdir(&n, e, d, 4) && !n && !c_readdir(&n, NULL, d, 0) && c_readdir(&n, NULL, d, 1) == FS_R_NULLPTR && c_readdir(NULL, e, d, 1) == FS_R_NULLPTR && c_readdir(&n, e, d, -1) == FS_R_INVALID_ARGUMENT && c_count(NULL, d) == FS_R_NULLPTR, "at the end");
    c_closedir(d);
    CHECK(c_readdir(&n, e, d, 1) == FS_R_INVALID_ARGUMENT && c_count(&n, d) == FS_R_INVALID_ARGUMENT, "a closed folder");
    CHECK(!c_opendir(&d, p[6], 1) && !c_readdir(&n, e, d, 5) && n == 1 && !strcmp(e->name, "dir") && !c_count(&count, d) && count == 1, "folders only");
    c_closedir(d);
    CHECK(!c_opendir(&d, p[6], 2 | FS_DIR_NO_FILE_SIZE) && !c_readdir(&n, e, d, 5) && n == 1 && !strcmp(e->name, "g") && !c_count(&count, d) && count == 1, "files only");
    c_closedir(d);
    CHECK(c_opendir(&d, p[6], 0) == FS_R_DIR_OPEN_MODE && c_opendir(&d, p[6], 7) == FS_R_DIR_OPEN_MODE && c_opendir(&d, p[1], 3) == FS_R_PATH_NOT_FOUND && c_opendir(&d, p[4], 0) == FS_R_DIR_OPEN_MODE && c_opendir(NULL, p[6], 3) == FS_R_NULLPTR, "OpenDirectory");
    CHECK(c_rmdir(p[2]) == FS_R_NOT_EMPTY && c_rmdir(p[1]) == FS_R_PATH_NOT_FOUND && c_rmdir(p[6]) == FS_R_INVALID_PATH && c_rmtree(p[6]) == FS_R_INVALID_PATH && c_rmtree(p[1]) == FS_R_PATH_NOT_FOUND, "what is not deleted");
    snprintf(line, sizeof line, "%s/in", p[2]);
    CHECK(c_rendir(p[2], line) == FS_R_INVALID_PATH && c_rendir(p[1], p[7]) == FS_R_PATH_NOT_FOUND && c_rendir(p[6], p[7]) == FS_R_INVALID_PATH && c_rendir(p[2], p[6]) == FS_R_INVALID_PATH && c_rendir(p[2], p[1]) == FS_R_ALREADY_EXISTS, "or renamed");
    CHECK(!c_rendir(p[2], p[7]) && c_type(p[2]) == -1 && !c_rendir(p[7], p[2]) && c_type(p[3]) == FS_ENTRY_FILE, "RenameDirectory");
    CHECK(!c_mkdir(p[7]) && !c_rmdir(p[7]) && c_type(p[7]) == -1 && c_clean(p[1]) == FS_R_PATH_NOT_FOUND && !c_rmtree(p[2]) && c_type(p[2]) == -1, "gone");
    CHECK(!c_mkdir(p[2]) && !c_create(p[3], 5) && !c_clean(p[6]) && !c_opendir(&d, p[6], 3) && !c_count(&count, d) && !count, "a mount can be emptied");
    c_closedir(d);
    // time and space
    FileTimeStampRaw t;
    uint8_t s[0x20];
    int64_t now = (int64_t)(plat_unix_time_ns() / 1000000000u), all = 0, left = 0;
    put(p[1], "g"), memset(&t, 0xee, sizeof t), memset(s, 0xee, sizeof s);
    CHECK(!R("27GetFileTimeStampRawForDebugEPNS0_16FileTimeStampRawEPKc", A(&t), A(p[1])) && t.time[0] > now - 100 && t.time[0] < now + 100 && t.time[1] == t.time[0] && t.time[2] == t.time[0] && !t.local, "time stamps");
    CHECK(!R("24GetFileTimeStampForDebugEPNS0_13FileTimeStampEPKc", A(s), A(p[1])) && !memcmp(s, &t, 0x19) && s[0x19] == 0xee, "0x19 bytes");
    CHECK(R("24GetFileTimeStampForDebugEPNS0_13FileTimeStampEPKc", A(s), A(p[4])) == FS_R_PATH_NOT_FOUND && R("24GetFileTimeStampForDebugEPNS0_13FileTimeStampEPKc", 0, A(p[4])) == FS_R_NULLPTR, "none");
    CHECK(!R("16GetFreeSpaceSizeEPlPKc", A(&left), A(m)) && left > 0 && !R("16GetFreeSpaceSizeEPlPKc", A(&left), A(p[6])) && !R("17GetTotalSpaceSizeEPlPKc", A(&all), A(p[6])) && all > left, "space");
    CHECK(R("16GetFreeSpaceSizeEPlPKc", A(&left), A(p[1])) == FS_R_INVALID_MOUNT_NAME && R("17GetTotalSpaceSizeEPlPKc", A(&all), A(p[4])) == FS_R_PATH_NOT_FOUND && R("16GetFreeSpaceSizeEPlPKc", 0, A(m)) == FS_R_NULLPTR && R("17GetTotalSpaceSizeEPlPKc", 0, A(m)) == FS_R_NULLPTR, "no space");
    CHECK(!c_delete(p[1]), "tidy");
}

static void other_paths(void) {
    uint64_t h = 0, d = 0, got = 0;
    int64_t v = 7, n = 0;
    char b[20] = "";
    CHECK(!c_open(&h, "content://a/b.bin", 1) && !strcmp(traced, "rom content://a/b.bin") && rom_open == 1 && !c_read(&got, h, 2, b, 3) && got == 3 && !strcmp(b, "234") && FS("15GetFileOpenModeENS0_10FileHandleE", h) == 1, "a RomFS file");
    CHECK(!R("11GetFileSizeEPlNS0_10FileHandleE", A(&v), h) && v == 10 && c_write(h, 0, b, 1, NULL) == FS_R_INVALID_ARGUMENT && c_flush(h) == FS_R_INVALID_ARGUMENT, "it is not written");
    c_close(h);
    CHECK(!rom_open && c_open(&h, "content:/a/b.bin", 2) == FS_R_UNSUPPORTED_OPEN && c_open(&h, "content:/no", 3) == FS_R_UNSUPPORTED_OPEN && c_open(NULL, "content:/e.bin", 1) == FS_R_UNSUPPORTED_OPEN &&
          c_open(&h, "content:/e.bin/", 1) == FS_R_PATH_NOT_FOUND && c_open(&h, "content:/a/../e.bin", 1) == FS_R_PATH_NOT_FOUND && is_noted("OpenFile content:/a/../e.bin 202 open"), "%s", failed);
    CHECK(c_type("content:/a") == FS_ENTRY_DIRECTORY && c_type("content:/a/") == FS_ENTRY_DIRECTORY && c_type("content:/") == FS_ENTRY_DIRECTORY && c_type("content:/e.bin") == FS_ENTRY_FILE && c_type("content:/e.bin/") == -1 && c_type("content:/a//b.bin") == -1, "types");
    CHECK(R("12GetEntryTypeEPNS0_18DirectoryEntryTypeEPKc", 0, A("content:/a")) == FS_R_INVALID && R("12GetEntryTypeEPNS0_18DirectoryEntryTypeEPKc", 0, A("temp:/")) == FS_R_INVALID_ARGUMENT && is_noted("GetEntryType temp:/ 2ee202"), "%s", failed);
    DirectoryEntry e[3];
    CHECK(!c_opendir(&d, "content:/a/", 3) && !strcmp(traced, "dir content:/a/") && !c_readdir(&n, e, d, 3) && n == 2 && e[0].type == FS_ENTRY_DIRECTORY && !strcmp(e[1].name, "b.bin") && e[1].size == 10, "a RomFS folder");
    c_closedir(d);
    CHECK(c_opendir(&d, "content:/e.bin", 3) == FS_R_PATH_NOT_FOUND && c_opendir(&d, "content:/../a", 3) == FS_R_PATH_NOT_FOUND && c_opendir(&d, "content:/../a", 0) == FS_R_DIR_OPEN_MODE, "none");
    uint32_t w[] = {c_create("content:/x", 1), c_delete("content:/e.bin"), c_mkdir("content:/x"), c_rmdir("content:/a"), c_rmtree("content:/a"), c_clean("content:/a"), c_rename("content:/e.bin", "content:/f"), c_rendir("content:/a", "rom2:/f")};
    for (int i = 0; i < 8; i++) CHECK(w[i] == FS_R_ROMFS_WRITE, "a change of the RomFS, %d: %x", i, w[i]);
    CHECK(R("24GetFileTimeStampForDebugEPNS0_13FileTimeStampEPKc", A(b), A("content:/e.bin")) == FS_R_NOT_IMPLEMENTED && !R("16GetFreeSpaceSizeEPlPKc", A(&v), A("content")) && !v && R("17GetTotalSpaceSizeEPlPKc", A(&v), A("content:/")) == FS_R_ROMFS_TOTAL_SPACE, "RomFS time and space");
    // the committed save
    CHECK(c_create("ro:/x", 1) == FS_R_UNSUPPORTED_OPEN && c_mkdir("ro:/x") == FS_R_UNSUPPORTED_OPEN && c_clean("ro:/") == FS_R_UNSUPPORTED_OPEN && c_rmtree("ro:/") == FS_R_UNSUPPORTED_OPEN && c_rename("ro:/a", "ro:/b") == FS_R_UNSUPPORTED_OPEN, "read only");
    static const char *const bad[] = {"temp:/../x", "temp:/a\\b", "temp:/a:b", "temp:/a.", "temp:x", "temp", NULL};
    for (int i = 0; i < 7; i++) CHECK(c_create(bad[i], 0) == FS_R_INVALID_PATH && c_open(&h, bad[i], 1) == FS_R_INVALID_PATH && c_opendir(&d, bad[i], 3) == FS_R_INVALID_PATH && c_rename(bad[i], "temp:/z") == FS_R_INVALID_PATH, "%s", bad[i]);
    CHECK(c_create("nomount:/x", 0) == FS_R_PATH_NOT_FOUND && R("16GetFreeSpaceSizeEPlPKc", A(&v), A("nomount")) == FS_R_PATH_NOT_FOUND && c_commit("nomount") == FS_R_PATH_NOT_FOUND && c_commit("content") == FS_R_PATH_NOT_FOUND && c_commit(NULL) == FS_R_PATH_NOT_FOUND, "no mount");
}

// ---- the save
static void save(void) {
    CHECK(!c_commit("save"), "Commit"), fs_save_flush();
    CHECK(!fs_save_busy(), "idle");
    *photo = 0;
    CHECK(!c_mkdir("save:/slot_00") && !c_create("save:/slot_00/progress.sav", 3) && fs_save_busy(), "a change that no Commit took");
    CHECK(!c_commit("save"), "Commit"), fs_save_flush();
    CHECK(!fs_save_busy() && c_type("ro:/slot_00/progress.sav") == FS_ENTRY_FILE, "the save has it");
    uint64_t h = opened("save:/slot_00/progress.sav", FS_OPEN_WRITE), r = 0;
    CHECK(!strcmp(photo, "save:/slot_00/progress.sav") && fs_save_busy(), "open for writing");
    CHECK(c_open(&r, "ro:/slot_00/progress.sav", FS_OPEN_WRITE) == FS_R_UNSUPPORTED_OPEN && c_open(&r, "ro:/no", FS_OPEN_WRITE) == FS_R_PATH_NOT_FOUND, "read only");
    changes = 0;
    CHECK(!c_write(h, 0, "new", 3, NULL) && changes == 1 && !R("11SetFileSizeENS0_10FileHandleEl", h, 3) && changes == 2 && writers == 1, "a write and a new size are changes");
    c_close(h);
    CHECK(changes == 3 && !writers, "and the end of it");
    CHECK(!R("14CommitSaveDataEPKc", A("save")), "CommitSaveData"), fs_save_flush();
    CHECK(holds("ro:/slot_00/progress.sav", "new"), "saved");
    uint32_t loads = fs_save_load_count();
    CHECK(holds("save:/slot_00/progress.sav", "new") && fs_save_load_count() == loads + 1, "a load is counted");
    put("save:/slot_00/xprogress.sav", "x"), CHECK(holds("save:/slot_00/xprogress.sav", "x") && fs_save_load_count() == loads + 1, "another file");
    // every call that changes the save says so
    for (int i = 0; i < 10; i++) {
        CHECK(!c_commit("save"), "commit"), fs_save_flush();
        uint32_t was = fs_save_commit_count();
        uint32_t x = i == 0 ? c_create("save:/n", 2) : i == 1 ? c_rename("save:/n", "save:/o") : i == 2 ? c_mkdir("save:/d") : i == 3 ? c_rendir("save:/d", "save:/e") : i == 4 ? c_rmdir("save:/e") : i == 5 ? (put("save:/p", "p"), 0) :
                     i == 6 ? c_delete("save:/p") : i == 7 ? c_mkdir("save:/d") : i == 8 ? c_rmtree("save:/d") : c_clean("save:/");
        CHECK(!x && fs_save_busy(), "change %d: %x", i, x);
        CHECK(!c_commit("save"), "commit"), fs_save_flush();
        CHECK(!fs_save_busy() && fs_save_commit_count() == was + 1, "commit %d", i);
    }
    put("save:/lost", "x"), c_unmount("save");
    CHECK(c_type("ro:/") == FS_ENTRY_DIRECTORY && !c_save("save") && c_type("save:/lost") == -1, "a change without a Commit is lost");
}

// A quick load: what the slots' files give while a folder is set.
static void quick_load(void) {
    char folder[1100], p[1200];
    uint64_t h = 0;
    snprintf(folder, sizeof folder, "%s/quick", profile);
    CHECK(!tree_make(folder) && plat_file_write((snprintf(p, sizeof p, "%s/a.sav", folder), p), "quick", 5) && !tree_make((snprintf(p, sizeof p, "%s/b.sav", folder), p)), "the quick save");
    CHECK(!c_mkdir("save:/slot_98") && !c_mkdir("save:/slot_98/in") && !c_mkdir("save:/slot_word") && !c_mkdir("save:/slot_"), "folders");
    static const char *const files_in[] = {"save:/slot_98/a.sav", "save:/slot_98/b.sav", "save:/slot_98/c.sav", "save:/slot_98/in/a.sav", "save:/slot_word/a.sav", "save:/slot_/a.sav", "save:/a.sav", "temp:/a.sav"};
    for (int i = 0; i < 8; i++) put(files_in[i], "slot!");
    fs_save_read_from(folder);
    CHECK(holds(files_in[0], "quick") && fs_save_read_from_hits() == 1 && strstr(t_log, "fs: quick load: save:/slot_98/a.sav read from "), "%s", t_log);
    CHECK(c_open(&h, files_in[1], 1) == FS_R_PATH_NOT_FOUND && c_open(&h, files_in[2], 1) == FS_R_PATH_NOT_FOUND && fs_save_read_from_hits() == 1, "never a file of the slot in its place");
    for (int i = 3; i < 8; i++) CHECK(holds(files_in[i], "slot!") && fs_save_read_from_hits() == 1, "%s is no slot's file", files_in[i]);
    char b[6] = "";
    h = opened(files_in[0], FS_OPEN_READ | FS_OPEN_WRITE);
    CHECK(!c_exact(h, 0, b, 5) && !strcmp(b, "slot!"), "written to, it is the slot's");
    c_close(h);
    static char far[FS_PATH + 32];
    memset(far, 'x', sizeof far - 1);
    fs_save_read_from(far);
    CHECK(c_open(&h, files_in[0], 1) == FS_R_PATH_NOT_FOUND && !fs_save_read_from_hits(), "too long a folder");
    far[FS_PATH - 3] = 0, fs_save_read_from(far);
    CHECK(c_open(&h, files_in[0], 1) == FS_R_PATH_NOT_FOUND, "too long with the file");
    fs_save_read_from(NULL);
    CHECK(holds(files_in[0], "slot!") && holds(files_in[1], "slot!"), "over");
    CHECK(!c_clean("save:/") && !c_clean("temp:/") && !c_commit("save"), "tidy"), fs_save_flush();
}

// Every way to ask for a flush reports one that failed, and a call that asks for none does none.
static void failed_flushes(void) {
    const int32_t flush = 1, plain = 2;
    CHECK(!c_create("temp:/a", 16) && !c_create("temp:/b", 16) && !c_create("temp:/c", 16), "files");
    uint64_t a = opened("temp:/a", FS_OPEN_WRITE), b = opened("temp:/b", FS_OPEN_READ), c = opened("temp:/c", FS_OPEN_WRITE);
    flushes = 0;
    CHECK(!c_write(a, 0, "data", 4, NULL) && !c_write(a, 0, "data", 4, &plain) && !c_flush(b) && !flushes, "no flush asked for");
    CHECK(!c_write(a, 0, "data", 4, &flush) && !c_flush(a) && !c_commit("temp") && flushes == 4, "%d flushes", flushes);
    flushes = 0, flush_fails_at = 0;
    CHECK(c_write(a, 0, "data", 4, &flush) == FS_R_INVALID_ARGUMENT && flushes == 1, "a flushed write");
    flushes = 0;
    CHECK(c_flush(a) == FS_R_INVALID_ARGUMENT && flushes == 1, "FlushFile");
    for (int k = 0; k < 2; k++) {
        flushes = 0, flush_fails_at = k;
        CHECK(c_commit("temp") == FS_R_INVALID_ARGUMENT && flushes == 2, "Commit flushes both files when file %d fails", k);
    }
    flush_fails_at = -1, flushes = 0;
    CHECK(!R("24CreateAndWriteFileAtOnceEPKcPKvm", A("temp:/w"), A("w"), 1) && flushes == 1, "a file written at once is flushed");
    c_close(a), c_close(b), c_close(c);
    flushes = 0;
    CHECK(!c_commit("temp") && !flushes, "Commit leaves closed files alone");
}

static int left_open(void) {
    int n = 0;
    for (int i = 0; i < NFILES; i++) n += files_slots[i].state != 0;
    for (int i = 0; i < NDIRS; i++) n += dirs_slots[i].state != 0;
    return n;
}

int main(int argc, char **argv) {
    static char here[1000];
    CHECK(plat_exe_path(here, sizeof here), "the test's folder");
    char *end = plat_last_sep(here);
    strcpy(end ? end + 1 : here, argc > 1 ? "fs_host_fatal" : "fs_host_profile");
    config.profile = here;
    if (argc > 1) {   // calls that stop the game, each in a process of its own
        int k = atoi(argv[1]);
        uint64_t h = 0;
        R("21MountTemporaryStorageEPKc", A("temp"));
        if (k == 0) c_unmount("gone");
        if (k == 1) put("temp:/a", "a"), h = opened("temp:/a", 1), c_close(h), c_close(h);
        if (k == 2) c_opendir(&h, "temp:/", 3), c_closedir(h), c_closedir(h);
        if (k == 3) c_close(7);
        if (k == 4) for (put("temp:/b", "b");;) opened("temp:/b", 1);
        if (k == 5) for (;;) c_opendir(&h, "temp:/", 3);
        if (k == 6) fs_host_set_profile("x");
        return 0;
    }
    char junk[1100];
    snprintf(junk, sizeof junk, "%s/temp/old/file", here), *strrchr(junk, '/') = 0, tree_make(junk);
    mounts();
    CHECK(c_type("temp:/old") == -1, "the temporary folder starts empty");
    int before = noted;
    CHECK(!c_create("temp:/ok", 1) && !c_delete("temp:/ok") && noted == before, "a call that succeeds is not noted");
    static const char *const m[] = {"save", "temp", "sd", "cache"};
    for (int i = 0; i < 4; i++) files_on(m[i]);
    other_paths();
    save();
    quick_load();
    failed_flushes();
    CHECK(!left_open(), "%d handles left open", left_open());
    for (int k = 0; k < 7; k++) {
        char line[2100];
        plat_exe_path(junk, sizeof junk), snprintf(line, sizeof line, "\"\"%s\" %d\"", junk, k);
#ifndef _WIN32
        snprintf(line, sizeof line, "\"%s\" %d > /dev/null", junk, k);
#endif
        CHECK(system(line) != 0, "%d should stop the game", k);
    }
    return t_result("the guest's file calls");
}
