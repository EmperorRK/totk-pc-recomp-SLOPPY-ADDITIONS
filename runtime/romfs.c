// The game's RomFS (fs.h): opening it at the start, and the files the running game opens, reads and lists.
//
// Its bytes are in <romfs>/romfs.bin, the player's extracted image, whose six IVFC levels and SHA-256 tools/extract.py
// verified. tools/romfs_index.py wrote the names into romfs-index.bin, next to totk.exe or at TOTK_ROMFS_INDEX, and what
// both files must be into romfs_config.h, so this file is compiled for each install. In place of a file, or beside them
// all, a file of a mod or of the port can be served; the steps in rom_start.h choose those before the game runs, and
// from then on nothing here changes: any thread reads without a lock, at a position of its own.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audio_cat.h"
#include "char_model.h"
#include "fs.h"
#include "fs_table.h"
#include "host.h"
#include "loadtime.h"
#include "loadwin.h"
#include "platform/platform.h"
#include "rom_files.h"
#include "rom_start.h"
#include "romfs_config.h"
#include "vk_itemtype.h"

enum { OPEN_MAX = 65536, NOTES = 16 };

// ---- the start
#ifndef ROMFS_MISSING
static void open_index(const char *path) {
    uint64_t size = 0;
    uint8_t *bytes = plat_file_read(path, &size), sum[32];   // stays: the names point into it
    char hex[65];
    if (!bytes) rt_fatal("RomFS index %s missing (tools/build_game.py writes it next to totk.exe)", path);
    rt_sha256(bytes, (size_t)size, sum);
    for (int i = 0; i < 32; i++) snprintf(hex + 2 * i, 3, "%02x", sum[i]);
    if (strcmp(hex, ROMFS_INDEX_SHA256))
        rt_fatal("RomFS index %s has SHA-256 %s, this build expects %s (rebuild with tools/build_game.py)", path, hex,
                 ROMFS_INDEX_SHA256);
    const char *wrong = rom_index_open(&rom, bytes, (size_t)size, ROMFS_IMAGE_SIZE);
    if (!wrong && rom.n != ROMFS_FILE_COUNT) wrong = "another number of files than this build expects";
    if (wrong) rt_fatal("RomFS index %s: %s", path, wrong);
    rt_log("RomFS index %s: SHA-256 ok, %llu files, %zu bytes", path, (unsigned long long)rom.n, (size_t)size);
}
#endif

static void start(void *arg) {
    (void)arg;
#ifdef ROMFS_MISSING
    rt_fatal("this build has no RomFS: tools/build_game.py found no index.json in its --romfs directory");
#else
    uint64_t t0 = plat_now_ns();
    char path[ROM_DIR];
    lw_begin(LW_FILES);
    rom_index_path(path);
    open_index(path);
    rom_need(snprintf(path, sizeof path, "%s/romfs.bin", rt_config()->romfs) < (int)sizeof path, "image path");
    rom_image_open(path, ROMFS_IMAGE_SIZE);
    rom_install_dir(path);
    rom_image_verify(ROMFS_IMAGE_SHA256, path);
    rom_patches_load();
    rom_made_grown();
    rom_sizes_build();
    rom_made_rest();
    size_t added = overlay_number(&overlays, &rom);
    lw_end(LW_FILES);
    rt_log("RomFS ready: %llu files, %zu overlays, %zu added, %.2f s", (unsigned long long)rom.n, overlays.n, added,
           (double)(plat_now_ns() - t0) / 1e9);
#endif
}

void fs_init(void) {
    static PlatOnce once = PLAT_ONCE_INIT;
    plat_once(&once, start, NULL);
}

// ---- what the rest of the port asks
uint64_t romfs_file_count(void) { return rom.n; }
const char *romfs_image_path(void) { return rom_image_path(); }
size_t romfs_overlay_count(void) { return overlays.n; }

const char *romfs_entry(uint64_t i, uint64_t *offset, uint64_t *size) {
    if (i >= rom.n) return NULL;
    RomFile f = rom_file(&rom, i);
    if (offset) *offset = f.offset;
    if (size) *size = f.size;
    return f.name;
}

const char *romfs_overlay(size_t k, const char **file, uint64_t *size, int *is_added) {
    if (k >= overlays.n) return NULL;
    const Overlay *o = &overlays.at[k];
    *file = o->path, *size = o->id.size, *is_added = o->file >= rom.n;
    return o->name;
}

const char *romfs_mod_file(const char *name) {
    const Overlay *o = overlay_find(&overlays, rom_find_all(&rom, name), name);
    return o ? o->path : NULL;
}

int romfs_file_exists(const char *name) { return name && *name && rom_find_all(&rom, name) != ROM_NONE; }

const char *romfs_find(const char *prefix, const char *suffix) {
    uint64_t i = rom_match(&rom, prefix, suffix, 0);
    return i == ROM_NONE ? NULL : rom_file(&rom, i).name;
}

static void *plain(const char *name, void *z, size_t zn, size_t *n) {   // unpacked when name says it is packed; frees z
    if (!z || !rom_ends(name, ".zs")) {
        *n = zn;
        return z;
    }
    void *raw = rom_unpack(z, zn, n);
    free(z);
    return raw;
}

void *romfs_read_plain(const char *name, size_t *n) {
    size_t zn = 0;
    void *z = rom_served(name, &zn, "its reader goes without");
    return plain(name, z, zn, n);
}

void *romfs_read_plain_file(const char *path, size_t *n) {
    uint64_t zn = 0;
    void *z = plat_file_read(path, &zn);
    return plain(path, z, (size_t)zn, n);
}

void fs_trace(const char *what, const char *path) {
    static uint64_t first;
    if (!(rt_trace & RT_TRACE_FS)) return;
    if (!first) first = plat_now_ns();
    rt_log("fs %8.3f %s %s", (double)(plat_now_ns() - first) / 1e9, what, path ? path : "(null)");
}

// ---- the last opens and who served them, for the crash report: a model a mod gave that did not load shows here. No lock:
// a note being written has no number, and one written while it was printed has another afterwards.
typedef struct { uint32_t number; const char *owner; char name[200]; } Note;
static Note notes[NOTES];
static uint32_t noted;

static void note_open(const char *name, const Overlay *o) {
    uint32_t number = __atomic_add_fetch(&noted, 1, __ATOMIC_RELAXED);
    Note *n = &notes[number % NOTES];
    __atomic_store_n(&n->number, 0, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    n->owner = o ? rom_owner(o) : "game";
    snprintf(n->name, sizeof n->name, "%s", name);
    __atomic_store_n(&n->number, number, __ATOMIC_RELEASE);
}

void romfs_crash_report(void) {
    uint32_t last = __atomic_load_n(&noted, __ATOMIC_ACQUIRE), count = last < NOTES ? last : NOTES;
    if (!last) return;
    rt_logf("  RomFS opens: %u this run, the last %u (oldest first) with what served them:\n", last, count);
    for (uint32_t number = last - count + 1; number != last + 1; number++) {
        const Note *n = &notes[number % NOTES];
        if (__atomic_load_n(&n->number, __ATOMIC_ACQUIRE) != number) continue;
        Note copy = *n;
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        copy.name[sizeof copy.name - 1] = 0;
        if (__atomic_load_n(&n->number, __ATOMIC_RELAXED) == number) rt_logf("    %s (%s)\n", copy.name, copy.owner);
    }
}

// ---- open files
typedef struct {
    const char *name;
    PlatFile *f;           // the overlay's; NULL: the image
    uint64_t at, size;     // where the file begins in it
    int sound;             // audio_cat.h
} Open;
FS_TABLE(opened, Open, OPEN_MAX);
static uint64_t total_opened, total_read;

int romfs_handle(uint64_t h) { return h >= ROMFS_HANDLE_BASE && h - ROMFS_HANDLE_BASE < OPEN_MAX; }
static Open *use(uint64_t h) { return romfs_handle(h) ? fs_table_use(&opened, h - ROMFS_HANDLE_BASE) : NULL; }
static void done(uint64_t h) { fs_table_done(&opened, h - ROMFS_HANDLE_BASE); }

void romfs_read_totals(uint64_t *files, uint64_t *bytes) {
    *files = __atomic_load_n(&total_opened, __ATOMIC_RELAXED);
    *bytes = __atomic_load_n(&total_read, __ATOMIC_RELAXED);
}

static int read_open(const Open *o, void *buf, uint64_t n, uint64_t off) {
    const uint8_t *map = rom_image_map();
    if (!o->f && !map) return rom_image_read(buf, n, o->at + off);
    if (!o->f) {
        memcpy(buf, map + o->at + off, (size_t)n);
        return 1;
    }
    for (uint64_t got = 0; got < n;) {
        uint64_t left = n - got;
        int64_t part = rom_pread(o->f, (uint8_t *)buf + got, left < 1u << 30 ? (uint32_t)left : 1u << 30, off + got);
        if (part <= 0) return 0;
        got += (uint64_t)part;
    }
    return 1;
}

// The file of a mod has to be the one the start looked at: its size is in the size table and in the game's listings.
static PlatFile *open_overlay(const Overlay *o) {
    PlatFile *f = plat_file_open(o->path);
    PlatFileId id;
    int same = f && plat_file_id(f, &id) && rom_same(&id, &o->id);
    if (f && !same && o->listed) rom_mods_listing_wrong(o->path);
    if (!same) rt_fatal("RomFS overlay %s is missing or changed since the start check (restart the game)", o->path);
    return f;
}

int romfs_with_file(uint64_t i, int (*use_it)(void *ctx, PlatFile *f, uint64_t base, uint64_t size), void *ctx) {
    const Overlay *over = overlay_find(&overlays, i, NULL);
    if (!over) {
        RomFile game = rom_file(&rom, i);
        return use_it(ctx, rom_image_file(), game.offset, game.size);
    }
    PlatFile *f = plat_file_open(over->path);   // one that is gone stops the game only when the game itself opens it
    if (!f) return 0;
    int r = use_it(ctx, f, 0, over->id.size);
    plat_file_close(f);
    return r;
}

uint32_t romfs_open(uint64_t *out, const char *name) {
    name = char_model_file(name);
    uint64_t i = rom_find_all(&rom, name);
    if (i == ROM_NONE) return FS_R_PATH_NOT_FOUND;
    const Overlay *over = overlay_find(&overlays, i, NULL);
    RomFile game = rom_file(&rom, i);
    Open o = {game.name, NULL, game.offset, game.size, audio_cat_from_path(game.name)};
    if (over) o.f = open_overlay(over), o.at = 0, o.size = over->id.size;
    // The game may start a stream behind its header, which it has from the sound bank, so the header is looked at here.
    if (o.sound != AUDIO_CAT_UNKNOWN && rom_ends(game.name, ".bwav")) {
        uint8_t head[AUDIO_CAT_BWAV_HEAD];
        uint64_t n = o.size < sizeof head ? o.size : sizeof head;
        if (n && read_open(&o, head, n, 0)) audio_cat_scan_bwav(head, n, o.sound);
    }
    int64_t slot = fs_table_add(&opened, &o);
    if (slot < 0) rt_fatal("RomFS file handle table full (%d)", OPEN_MAX);
    *out = ROMFS_HANDLE_BASE + (uint64_t)slot;
    __atomic_add_fetch(&total_opened, 1, __ATOMIC_RELAXED);
    note_open(game.name, over);
    vk_itemtype_opened(i, game.name);
    return 0;
}

uint32_t romfs_read(uint64_t *out, uint64_t h, int64_t offset, void *buffer, uint64_t size) {
    const Open *o = out && offset >= 0 && (buffer || !size) ? use(h) : NULL;
    if (!o) return FS_R_INVALID;
    uint64_t off = (uint64_t)offset;
    if (off > o->size) {
        done(h);
        return FS_R_INVALID;
    }
    uint64_t n = size < o->size - off ? size : o->size - off;
    int sound = o->sound;
    if (!read_open(o, buffer, n, off)) rt_fatal("RomFS read failure in %s at %#llx", o->name, (unsigned long long)off);
    done(h);
    *out = n;
    __atomic_add_fetch(&total_read, n, __ATOMIC_RELAXED);
    if (sound != AUDIO_CAT_UNKNOWN && n) {
        if (!off) audio_cat_scan_bwav(buffer, n, sound);
        audio_cat_tag_range((uint64_t)(uintptr_t)buffer, n, sound);
    }
    return 0;
}

uint32_t romfs_size(int64_t *out, uint64_t h) {
    const Open *o = out ? use(h) : NULL;
    if (!o) return FS_R_INVALID;
    *out = (int64_t)o->size;
    done(h);
    return 0;
}

const char *romfs_handle_name(uint64_t h) {
    const Open *o = use(h);
    const char *name = o ? o->name : NULL;   // the name stays when the file is closed
    if (o) done(h);
    return name;
}

void romfs_close(uint64_t h) {
    Open o;
    if (!romfs_handle(h) || !fs_table_remove(&opened, h - ROMFS_HANDLE_BASE, &o))
        rt_fatal("RomFS: close of invalid file handle %#llx", (unsigned long long)h);
    if (o.f) plat_file_close(o.f);
}

// ---- names and folders
int romfs_type(const char *name) {
    if (*name && rom_find_all(&rom, name) != ROM_NONE) return FS_ENTRY_FILE;
    return rom_folder(&rom, name) ? FS_ENTRY_DIRECTORY : -1;
}

typedef struct { int (*cb)(const char *name, int kind, uint64_t size, void *ctx); void *ctx; } List;

static int list_one(const char *name, uint64_t i, void *ctx) {
    const List *l = ctx;
    if (i == ROM_NONE) return l->cb(name, PLAT_FS_DIR, 0, l->ctx);
    const Overlay *o = overlay_find(&overlays, i, NULL);
    return l->cb(name, PLAT_FS_FILE, o ? o->id.size : rom_file(&rom, i).size, l->ctx);
}

int romfs_list(const char *folder, int (*cb)(const char *name, int kind, uint64_t size, void *ctx), void *ctx) {
    int r = rom_list(&rom, folder, list_one, &(List){cb, ctx});
    rom_need(r >= 0, "no memory for a folder listing");
    return r;
}
