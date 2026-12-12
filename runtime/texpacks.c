// HD texture packs for the menu's Texture packs tab (texpacks.h): the packs among the mods read at start, and the
// import of a downloaded pack archive into the mods folder.
//
// Unpack into a private directory on the mods volume. Only publish the validated RomFS, by one non-replacing
// rename. A wrapper's other mods, code and cheats must never become part of the installed pack.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "host.h"
#include "mods.h"
#include "platform/platform.h"
#include "texpacks.h"
#include "folder_pick.h"

#define STAGING ".texpack-import-"
#define HDPACKS_V1_GROW_KIB 3419000u

int texpacks_staging(const char *name) { return !strncmp(name, STAGING, sizeof STAGING - 1); }

typedef struct { uint64_t count, bytes; } Inventory;
static int count_texture(const char *name, int kind, uint64_t size, void *ctx) {
    Inventory *inv = ctx;
    size_t n = strlen(name);
    if (kind == PLAT_FS_FILE && size && n > 5 && !strcasecmp(name + n - 5, ".txtg")) {
        inv->count++;
        inv->bytes += size;
    }
    return 1;
}

uint64_t texpacks_inspect(const char *romfs, int *hdpack_4k) {
    *hdpack_4k = 0;
    uint64_t grow = res_heapdef_file_tex_grow_kib(romfs);
    if (!grow) return 0;
    char dir[4096];
    Inventory inv = {0};
    if (snprintf(dir, sizeof dir, "%s/TexToGo", romfs) >= (int)sizeof dir || plat_fs_kind(dir) != PLAT_FS_DIR ||
        plat_fs_list(dir, count_texture, &inv) != PLAT_FS_OK || !inv.count) return 0;
    // The full HDPacks 4K v1.0 payload, independent of the archive name or compression. A heap patch alone
    // must not make the menu report that the player has the pack.
    *hdpack_4k = grow == HDPACKS_V1_GROW_KIB && inv.count == 10407 && inv.bytes == 6941198653ull;
    return grow;
}

// ---- the import
static PlatMutex lock = PLAT_MUTEX_INIT;
static TexPacksState state = TEXPACKS_IDLE;
static char text[1024];
static uint64_t started_ms, done_secs;

static void set_state(TexPacksState s, const char *fmt, const char *a, const char *b) {
    plat_mutex_lock(&lock);
    state = s;
    snprintf(text, sizeof text, fmt, a ? a : "", b ? b : "");
    if (s != TEXPACKS_UNPACKING) done_secs = (plat_now_ms() - started_ms) / 1000;
    plat_mutex_unlock(&lock);
}

TexPacksState texpacks_import_state(char *out, size_t cap, uint64_t *seconds) {
    plat_mutex_lock(&lock);
    TexPacksState s = state;
    if (out && cap) snprintf(out, cap, "%s", text);
    if (seconds) *seconds = s == TEXPACKS_UNPACKING ? (plat_now_ms() - started_ms) / 1000 : done_secs;
    plat_mutex_unlock(&lock);
    return s;
}

// Deletes path and everything under it. Links (junctions) are removed, never followed.
static int remove_cb(const char *name, int kind, uint64_t size, void *ctx);
static void remove_tree(const char *path) {
    if (plat_fs_kind(path) == PLAT_FS_DIR) {
        plat_fs_list(path, remove_cb, (void *)path);
        plat_fs_rmdir(path);
    } else {
        plat_fs_unlink(path);
    }
}
static int remove_cb(const char *name, int kind, uint64_t size, void *ctx) {
    (void)size;
    char p[4096];
    if (snprintf(p, sizeof p, "%s/%s", (const char *)ctx, name) >= (int)sizeof p) return 1;
    if (kind == PLAT_FS_DIR) remove_tree(p);
    else if (kind == PLAT_FS_LINK) {
        if (plat_fs_rmdir(p) != PLAT_FS_OK) plat_fs_unlink(p);
    }
    else plat_fs_unlink(p);
    return 1;
}

// Find the shallowest RomFS. Two at the same depth need a choice the importer cannot make.
typedef struct { char found[4096]; int best, ambiguous; } Find;
static void find_root(const char *dir, int depth, Find *f);
typedef struct { const char *dir; int depth; Find *f; } FindCtx;
static int find_cb(const char *name, int kind, uint64_t size, void *ctx) {
    (void)size;
    FindCtx *c = ctx;
    if (kind != PLAT_FS_DIR || !strcasecmp(name, "romfs")) return 1;
    char p[4096];
    if (snprintf(p, sizeof p, "%s/%s", c->dir, name) < (int)sizeof p) find_root(p, c->depth + 1, c->f);
    return 1;
}
static void find_root(const char *dir, int depth, Find *f) {
    if (depth > 4 || (f->best >= 0 && depth > f->best)) return;
    char r[4096];
    // "romfs" or "RomFS" (HDPacks' spelling), for file systems that tell case apart
    if ((snprintf(r, sizeof r, "%s/romfs", dir) < (int)sizeof r && plat_fs_kind(r) == PLAT_FS_DIR) ||
        (snprintf(r, sizeof r, "%s/RomFS", dir) < (int)sizeof r && plat_fs_kind(r) == PLAT_FS_DIR)) {
        f->ambiguous = f->best == depth;
        snprintf(f->found, sizeof f->found, "%s", r);
        f->best = depth;
        return;
    }
    FindCtx c = {dir, depth, f};
    plat_fs_list(dir, find_cb, &c);
}

// Only ordinary files and directories may be installed. Validate before opening a table in the extracted tree.
typedef struct { char path[4096]; int ok; } Tree;
static int check_entry(const char *name, int kind, uint64_t size, void *ctx) {
    (void)size;
    Tree *t = ctx;
    size_t n = strlen(t->path);
    if (kind == PLAT_FS_LINK || snprintf(t->path + n, sizeof t->path - n, "/%s", name) >= (int)(sizeof t->path - n))
        t->ok = 0;
    else if (kind == PLAT_FS_DIR && plat_fs_list(t->path, check_entry, t) != PLAT_FS_OK)
        t->ok = 0;
    t->path[n] = 0;
    return t->ok;
}

static const char *base_name(const char *p) {
    const char *b = p;
    for (const char *q = p; *q; q++)
        if (*q == '/' || *q == '\\') b = q + 1;
    return b;
}

static void import_main(void *arg) {
    char *archive = arg, tmp[2304], dest[2304], name[256], err[512] = "";
    char unpack[2400], ready[2400], romfs[2450];
    const char *mods = mods_dir();
    int created = 0;
    if (!*mods || snprintf(name, sizeof name, "%s", base_name(archive)) >= (int)sizeof name) {
        snprintf(err, sizeof err, "check the mods folder and shorten the archive name");
        goto fail;
    }
    char *dot = strrchr(name, '.');
    if (!dot || dot == name || (strcasecmp(dot, ".zip") && strcasecmp(dot, ".7z") && strcasecmp(dot, ".rar"))) {
        snprintf(err, sizeof err, "choose a ZIP, 7z or RAR archive");
        goto fail;
    }
    *dot = 0;
    if (name[0] == '.' || strchr(name, '|') || strlen(name) > 248) {
        snprintf(err, sizeof err, "rename the archive using a shorter, visible mod name without |");
        goto fail;
    }
    plat_file_mkdir_p(mods);
    snprintf(tmp, sizeof tmp, "%s/" STAGING "%u-%llu", mods, plat_process_id(), (unsigned long long)plat_now_ns());
    snprintf(unpack, sizeof unpack, "%s/archive", tmp);
    snprintf(ready, sizeof ready, "%s/ready", tmp);
    snprintf(romfs, sizeof romfs, "%s/romfs", ready);
    // Room for the unpacked pack: the archive's textures are compressed already, so it unpacks to about its own size.
    int64_t size = plat_file_size(archive);
    uint64_t free_bytes = 0, total = 0;
    if (size > 0 && plat_fs_space(mods, &free_bytes, &total) && free_bytes < (uint64_t)size + (uint64_t)size / 4) {
        snprintf(err, sizeof err, "%llu MB free in the mods folder's drive, about %llu MB needed",
                 (unsigned long long)(free_bytes >> 20), (unsigned long long)(((uint64_t)size + (uint64_t)size / 4) >> 20));
        goto fail;
    }
    if (size <= 0) {
        snprintf(err, sizeof err, "the archive is empty or unreadable");
        goto fail;
    }
    created = plat_fs_mkdir(tmp) == PLAT_FS_OK;
    if (!created || plat_fs_mkdir(unpack) != PLAT_FS_OK || plat_fs_mkdir(ready) != PLAT_FS_OK) {
        snprintf(err, sizeof err, "cannot create a temporary folder in the mods folder");
        goto fail;
    }
    rt_log("texpacks: unpacking %s (%lld MB) into %s", archive, (long long)(size >> 20), unpack);
    if (!plat_unpack(archive, unpack, err, sizeof err)) goto fail;
    Find f = {.best = -1};
    find_root(unpack, 0, &f);
    if (f.best < 0 || f.ambiguous) {
        snprintf(err, sizeof err, "%s", f.ambiguous ? "multiple RomFS folders found. Choose a single pack."
                                                    : "no RomFS folder found. Choose the full texture archive.");
        goto fail;
    }
    Tree tree = {.ok = 1};
    snprintf(tree.path, sizeof tree.path, "%s", f.found);
    if (plat_fs_list(tree.path, check_entry, &tree) != PLAT_FS_OK || !tree.ok) {
        snprintf(err, sizeof err, "the texture folder contains links or unreadable paths");
        goto fail;
    }
    int hd;
    uint64_t grow = texpacks_inspect(f.found, &hd);
    if (!grow || (grow == HDPACKS_V1_GROW_KIB && !hd)) {
        snprintf(err, sizeof err, "choose the full pack with TexToGo textures and a texture heap table, not a patch");
        goto fail;
    }
    if (plat_fs_rename(f.found, romfs, 1) != PLAT_FS_OK) {
        snprintf(err, sizeof err, "cannot prepare the texture folder");
        goto fail;
    }
    int status = PLAT_FS_EXISTS;
    for (int k = 1; status == PLAT_FS_EXISTS && k <= 99; k++) {
        if (k == 1) snprintf(dest, sizeof dest, "%s/%s", mods, name);
        else snprintf(dest, sizeof dest, "%s/%s (%d)", mods, name, k);
        if (strlen(dest) + sizeof "/romfs" > sizeof ((ModInfo *)0)->romfs) {
            snprintf(err, sizeof err, "the mod path is too long. Shorten the archive name.");
            goto fail;
        }
        if (plat_fs_kind(dest) == PLAT_FS_MISSING) status = plat_fs_rename(ready, dest, 1);
    }
    if (status != PLAT_FS_OK) {
        snprintf(err, sizeof err, "cannot install the pack. Check write access or rename the archive.");
        goto fail;
    }
    remove_tree(tmp);
    rt_log("texpacks: %s unpacked to %s; it loads at the next start", archive, dest);
    set_state(TEXPACKS_DONE, "%s", base_name(dest), NULL);
    free(archive);
    return;
fail:
    if (created) remove_tree(tmp);
    rt_log("texpacks: importing %s failed: %s", archive, err);
    set_state(TEXPACKS_FAILED, "%s", err, NULL);
    free(archive);
}

static void picked(const char *path, void *ctx) {
    (void)ctx;
    if (!path) {
        set_state(TEXPACKS_IDLE, "%s", "", NULL);
        return;
    }
    char *copy = strdup(path);
    plat_mutex_lock(&lock);
    started_ms = plat_now_ms();
    plat_mutex_unlock(&lock);
    set_state(TEXPACKS_UNPACKING, "%s", base_name(path), NULL);
    if (!copy || !plat_thread_spawn(import_main, copy, "texpack import", 0)) {
        free(copy);
        set_state(TEXPACKS_FAILED, "%s", "cannot start the import thread", NULL);
    }
}

static int begin_import(void) {
    plat_mutex_lock(&lock);
    int busy = state == TEXPACKS_PICKING || state == TEXPACKS_UNPACKING;
    if (!busy) state = TEXPACKS_PICKING;
    plat_mutex_unlock(&lock);
    return !busy;
}

void texpacks_import_file(const char *path) {
    if (begin_import()) picked(path, NULL);
}

void texpacks_import_start(const char *type_name) {
    if (begin_import()) file_pick("", type_name, "zip;7z;rar", picked, NULL);
}
