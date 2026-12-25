// totk --probe-fs: what tests/fs_host_test.c cannot show, as it has no game files and no guest calls. The nn::fs
// functions are called as the game calls them, by address, and must give the bytes of romfs.bin at the places the index
// names, and those of every overlay file; listings must hold what is really there. The save goes to a profile of the
// probe's own. Prints counts, no names of game files.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dirtree.h"
#include "fs.h"
#include "host.h"
#include "platform/platform.h"

static int failed, checked;
#define CHECK(ok, ...) ((void)(checked++, (ok) || (failed++, printf("  FAIL: " __VA_ARGS__), putchar('\n'))))

// ---- calls as the guest makes them
static Cpu *cpu;
static const char *const symbols[] = {   // every call below; they get their addresses before the first one runs
    "_ZN2nn2fs10CreateFileEPKcl",
    "_ZN2nn2fs10DeleteFileEPKc",
    "_ZN2nn2fs11GetFileSizeEPlNS0_10FileHandleE",
    "_ZN2nn2fs12GetEntryTypeEPNS0_18DirectoryEntryTypeEPKc",
    "_ZN2nn2fs13MountSaveDataEPKcRKNS_7account3UidE",
    "_ZN2nn2fs13OpenDirectoryEPNS0_15DirectoryHandleEPKci",
    "_ZN2nn2fs13ReadDirectoryEPlPNS0_14DirectoryEntryENS0_15DirectoryHandleEl",
    "_ZN2nn2fs14CloseDirectoryENS0_15DirectoryHandleE",
    "_ZN2nn2fs15CreateDirectoryEPKc",
    "_ZN2nn2fs22GetDirectoryEntryCountEPlNS0_15DirectoryHandleE",
    "_ZN2nn2fs24InitializeForApplicationEv",
    "_ZN2nn2fs6CommitEPKc",
    "_ZN2nn2fs7UnmountEPKc",
    "_ZN2nn2fs8MountRomEPKcPvm",
    "_ZN2nn2fs8OpenFileEPNS0_10FileHandleEPKci",
    "_ZN2nn2fs8ReadFileEPmNS0_10FileHandleElPvm",
    "_ZN2nn2fs9CloseFileENS0_10FileHandleE",
    "_ZN2nn2fs9WriteFileENS0_10FileHandleElPKvmRKNS0_11WriteOptionE",
};
enum { SYMBOLS = sizeof symbols / sizeof *symbols };
static uint64_t address[SYMBOLS];
static void get_addresses(void) {
    for (int i = 0; i < SYMBOLS; i++) {
        GuestFn fn = hostfn_override(symbols[i]);
        if (!fn) rt_fatal("probe-fs: nobody answers %s", symbols[i]);
        address[i] = hostfn_register(symbols[i], fn);
    }
}
static uint64_t call(const char *symbol, const uint64_t a[6]) {
    int i = 0;
    while (i < SYMBOLS && strcmp(symbols[i], symbol)) i++;
    if (i == SYMBOLS) rt_fatal("probe-fs: %s is not in the list of calls", symbol);
    for (int r = 0; r < 19; r++) cpu->x[r] = 0xdead0000u + (unsigned)r;   // a caller cannot count on them, nor may the call
    return rt_call(cpu, address[i], 6, a[0], a[1], a[2], a[3], a[4], a[5]);
}
#define A(p) ((uint64_t)(uintptr_t)(p))
#define FS(symbol, ...) call("_ZN2nn2fs" symbol, (const uint64_t[6]){__VA_ARGS__})

static uint32_t open_file(uint64_t *h, const char *path, int mode) { return (uint32_t)FS("8OpenFileEPNS0_10FileHandleEPKci", A(h), A(path), (uint64_t)mode); }
static void close_file(uint64_t h) { FS("9CloseFileENS0_10FileHandleE", h); }
static uint32_t read_at(uint64_t *got, uint64_t h, uint64_t at, void *to, uint64_t n) { return (uint32_t)FS("8ReadFileEPmNS0_10FileHandleElPvm", A(got), h, at, A(to), n); }
static int type_of(const char *path) {
    int32_t type = -1;
    return FS("12GetEntryTypeEPNS0_18DirectoryEntryTypeEPKc", A(&type), A(path)) << 32 ? -1 : type;
}

// ---- one file: its type, size and bytes (the start and the end of a large one) against `from` at `base`
enum { PART = 4 << 20 };
static uint8_t *mine, *real;
static uint64_t compared;

static int same_part(uint64_t h, PlatFile *from, uint64_t base, uint64_t at, uint64_t n) {
    uint64_t got = 0;
    compared += n;
    return !read_at(&got, h, at, mine, n) && got == n && plat_file_pread(from, real, (uint32_t)n, base + at) == (int64_t)n && !memcmp(mine, real, n);
}

static int same_file(const char *name, PlatFile *from, uint64_t base, uint64_t size) {
    char path[4200];
    uint64_t h = 0, got = 1;
    int64_t told = -1;
    snprintf(path, sizeof path, "rom:/%s", name);
    if (!from || type_of(path) != FS_ENTRY_FILE || open_file(&h, path, FS_OPEN_READ)) return 0;
    uint64_t n = size < PART ? size : PART;
    int ok = !(uint32_t)FS("11GetFileSizeEPlNS0_10FileHandleE", A(&told), h) && told == (int64_t)size && same_part(h, from, base, 0, n) &&
             same_part(h, from, base, size - n, n) && !read_at(&got, h, size, mine, 1) && !got && read_at(&got, h, size + 1, mine, 1);
    close_file(h);
    return ok;
}

static void game_files(void) {
    enum { SAMPLES = 400 };
    PlatFile *image = plat_file_open(romfs_image_path());
    uint64_t n = romfs_file_count(), largest = 0, most = 0, size, at;
    size_t overlays = romfs_overlay_count(), k = 0;
    char *replaced = calloc(n ? n : 1, 1);
    if (!image || !replaced) rt_fatal("probe-fs: the RomFS image cannot be opened");
    for (uint64_t i = 0; i < n; i++) {   // both are in name order, the overlays that add a file last
        const char *name = romfs_entry(i, NULL, &size), *file;
        int added, order = 1;
        uint64_t s;
        while (k < overlays && (order = strcmp(romfs_overlay(k, &file, &s, &added), name)) < 0) k++;
        replaced[i] = k < overlays && !order;
        if (!replaced[i] && size > most) largest = i, most = size;
    }
    int ok = 0, tried = 0;
    for (uint64_t s = 0; s <= SAMPLES; s++) {
        uint64_t i = s < SAMPLES ? s * n / SAMPLES : largest;
        if (replaced[i]) continue;
        const char *name = romfs_entry(i, &at, &size);
        int same = same_file(name, image, at, size);
        CHECK(same, "game file number %llu", (unsigned long long)i);
        ok += same, tried++;
    }
    printf("romfs: %d of %d game files equal romfs.bin\n", ok, tried);
    plat_file_close(image);
    free(replaced);
    ok = 0;
    for (k = 0; k < overlays; k++) {
        const char *file, *name;
        int added;
        name = romfs_overlay(k, &file, &size, &added);
        PlatFile *f = plat_file_open(file);
        int same = same_file(name, f, 0, size);
        if (f) plat_file_close(f);
        CHECK(same, "overlay %zu (%s)", k, added ? "a new file" : "in place of a game file");
        ok += same;
    }
    printf("romfs: %d of %zu overlay files are served; %.0f MiB compared in all\n", ok, overlays, compared / 1048576.0);
}

// ---- listings
typedef struct { char name[769]; uint8_t pad0[3]; int8_t type; uint8_t pad1[3]; int64_t size; } Entry;

// Lists a folder and everything below it. Each entry must be of the type and size its own path tells.
static void walk(const char *path, int64_t *folders, int64_t *files_seen) {
    static int64_t bad;
    uint64_t d = 0;
    int64_t count = -1, n = 0, seen = 0;
    if ((uint32_t)FS("13OpenDirectoryEPNS0_15DirectoryHandleEPKci", A(&d), A(path), FS_DIR_DIRECTORIES | FS_DIR_FILES)) {
        CHECK(0, "a folder that was listed does not open");
        return;
    }
    FS("22GetDirectoryEntryCountEPlNS0_15DirectoryHandleE", A(&count), d);
    Entry *e = malloc(64 * sizeof *e);
    if (!e) rt_fatal("probe-fs: out of memory");
    while (!(uint32_t)FS("13ReadDirectoryEPlPNS0_14DirectoryEntryENS0_15DirectoryHandleEl", A(&n), A(e), d, 64) && n > 0)
        for (int64_t i = 0; i < n; i++, seen++) {
            char below[4200];
            snprintf(below, sizeof below, "%s%s%s", path, path[strlen(path) - 1] == '/' ? "" : "/", e[i].name);
            bad += type_of(below) != e[i].type;
            if (e[i].type == FS_ENTRY_DIRECTORY) ++*folders, walk(below, folders, files_seen);
            else ++*files_seen;
        }
    bad += seen != count;
    FS("14CloseDirectoryENS0_15DirectoryHandleE", d);
    free(e);
    if (!strcmp(path, "rom:/")) CHECK(!bad, "%lld entries of another type, or listings of another length", (long long)bad);
}

static void listings(void) {
    int64_t folders = 0, files_seen = 0, want = (int64_t)romfs_file_count();
    for (size_t k = 0; k < romfs_overlay_count(); k++) {
        const char *file;
        uint64_t size;
        int added;
        romfs_overlay(k, &file, &size, &added);
        want += added;
    }
    walk("rom:/", &folders, &files_seen);
    CHECK(files_seen == want, "%lld files are listed, there are %lld", (long long)files_seen, (long long)want);
    printf("romfs: %lld folders list all %lld files\n", (long long)folders, (long long)files_seen);
}

// ---- a save written, committed and read again
static void a_save(void) {
    char temp[PLAT_PATH_MAX * 3], folder[PLAT_PATH_MAX * 3 + 64];
    static uint8_t data[100000], back[sizeof data];
    uint64_t uid[2], h = 0, got = 0;
    if (!plat_temp_dir(temp, sizeof temp)) rt_fatal("probe-fs: no temporary folder");
    snprintf(folder, sizeof folder, "%s/totk-probe-fs-%u", temp, plat_process_id());
    fs_host_set_profile(folder);
    account_uid(uid);
    for (size_t i = 0; i < sizeof data; i++) data[i] = (uint8_t)(i * 31 >> 3);
    for (int run = 0; run < 2; run++) {   // the second one finds what the first one saved, and saves nothing itself
        CHECK(!(uint32_t)FS("13MountSaveDataEPKcRKNS_7account3UidE", A("save"), A(uid)), "MountSaveData");
        if (run) CHECK(!open_file(&h, "save:/slot/a.sav", FS_OPEN_READ) && !read_at(&got, h, 0, back, sizeof back) && got == sizeof back && !memcmp(back, data, sizeof data), "the saved bytes");
        else
            CHECK(!(uint32_t)FS("15CreateDirectoryEPKc", A("save:/slot")) && !(uint32_t)FS("10CreateFileEPKcl", A("save:/slot/a.sav"), 0) &&
                  !open_file(&h, "save:/slot/a.sav", FS_OPEN_WRITE | FS_OPEN_APPEND) &&
                  !(uint32_t)FS("9WriteFileENS0_10FileHandleElPKvmRKNS0_11WriteOptionE", h, 0, A(data), sizeof data, A(&(int32_t){1})), "a save");
        if (h) close_file(h);
        if (!run) CHECK(!(uint32_t)FS("6CommitEPKc", A("save")), "Commit");
        else CHECK(!(uint32_t)FS("10DeleteFileEPKc", A("save:/slot/a.sav")), "DeleteFile");
        fs_save_flush();
        FS("7UnmountEPKc", A("save"));
    }
    FS("13MountSaveDataEPKcRKNS_7account3UidE", A("save"), A(uid));
    CHECK(type_of("save:/slot/a.sav") == FS_ENTRY_FILE, "a file deleted without a Commit is back");
    FS("7UnmountEPKc", A("save"));
    CHECK(!tree_delete(folder, 2000, NULL), "the probe's profile is not deleted");
    printf("save: written, committed and read again\n");
}

int probe_fs(void) {
    enum { STACK = 0x10000 };
    uint8_t *stack = mem_kernel_alloc(STACK, 16);
    cpu = plat_aligned_alloc((sizeof *cpu + 63) & ~(size_t)63, 64);
    mine = malloc(PART), real = malloc(PART);
    if (!stack || !cpu || !mine || !real) rt_fatal("probe-fs: out of memory");
    memset(cpu, 0, sizeof *cpu);
    rt_fpcr_threshold(cpu);
    cpu->sp = A(stack) + STACK, cpu->excl_addr = ~0ull;
    for (int r = 19; r < 30; r++) cpu->x[r] = 0x1900u + (unsigned)r;
    get_addresses();
    FS("24InitializeForApplicationEv", 0);
    CHECK(!(uint32_t)FS("8MountRomEPKcPvm", A("rom"), 0, 0), "MountRom");
    game_files();
    listings();
    a_save();
    for (int r = 19; r < 30; r++) CHECK(cpu->x[r] == 0x1900u + (unsigned)r, "x%d is changed after the calls", r);
    CHECK(cpu->sp == A(stack) + STACK, "sp is changed after the calls");
    mem_kernel_free(stack, STACK);
    plat_aligned_free(cpu);
    free(mine), free(real);
    printf("probe-fs: %s (%d checks, %d failed)\n", failed ? "FAILED" : "passed", checked, failed);
    return failed != 0;
}
