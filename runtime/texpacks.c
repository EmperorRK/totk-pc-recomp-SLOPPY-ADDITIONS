// HD texture packs for the menu's Texture packs tab (texpacks.h): the packs among the mods read at start, and the
// import of a downloaded pack archive into the mods folder.
//
// The import runs on a thread of its own, as the archive is several GB: the chosen archive is unpacked by the system's
// own unpacker (plat_unpack: Windows' tar.exe) into a hidden folder in the mods folder, so the move that follows stays
// on one volume. The shallowest folder there that holds a romfs folder (the pack's own top folder, a title id folder,
// atmosphere/contents/<id>) then becomes mods/<archive name>, and the rest is deleted. A failure deletes everything the
// import made; the mods already there are never touched.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "host.h"
#include "mods.h"
#include "platform/platform.h"
#include "texpacks.h"
#include "folder_pick.h"

// ---- the packs among the mods read at start
static TexPack packs[64];
static int npacks = -1;

static void find_packs(void) {
    if (npacks >= 0) return;
    npacks = 0;
    for (int i = 0; i < mods_count() && npacks < (int)(sizeof packs / sizeof *packs); i++) {
        const ModInfo *m = mods_at(i);
        if (!m->romfs[0]) continue;
        uint64_t grow = res_heapdef_file_tex_grow_kib(m->romfs);
        if (grow) packs[npacks++] = (TexPack){i, grow};
    }
}

int texpacks_count(void) {
    find_packs();
    return npacks;
}

const TexPack *texpacks_at(int i) {
    find_packs();
    return i >= 0 && i < npacks ? &packs[i] : NULL;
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

// The shallowest folder at or under dir (depth at most 4) that holds a romfs folder, into out; 1 when found.
typedef struct { char found[4096]; int depth, best; } Find;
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
    if (depth > 4 || (f->best >= 0 && depth >= f->best)) return;
    char r[4096];
    // "romfs" or "RomFS" (HDPacks' spelling), for file systems that tell case apart
    if ((snprintf(r, sizeof r, "%s/romfs", dir) < (int)sizeof r && plat_fs_kind(r) == PLAT_FS_DIR) ||
        (snprintf(r, sizeof r, "%s/RomFS", dir) < (int)sizeof r && plat_fs_kind(r) == PLAT_FS_DIR)) {
        snprintf(f->found, sizeof f->found, "%s", dir);
        f->best = depth;
        return;
    }
    FindCtx c = {dir, depth, f};
    plat_fs_list(dir, find_cb, &c);
}

static const char *base_name(const char *p) {
    const char *b = p;
    for (const char *q = p; *q; q++)
        if (*q == '/' || *q == '\\') b = q + 1;
    return b;
}

static void import_main(void *arg) {
    char *archive = arg, tmp[4096], dest[4096], name[256], err[512] = "";
    const char *mods = mods_dir();
    // mods/<archive name without its extension>; '|' separates the mods order keys, so it may not be in a mod's name
    snprintf(name, sizeof name, "%s", base_name(archive));
    char *dot = strrchr(name, '.');
    if (dot && dot != name) *dot = 0;
    for (char *q = name; *q; q++)
        if (*q == '|') *q = '-';
    snprintf(dest, sizeof dest, "%s/%s", mods, name);
    for (int k = 2; plat_fs_kind(dest) != PLAT_FS_MISSING && k < 100; k++)
        snprintf(dest, sizeof dest, "%s/%s (%d)", mods, name, k);
    snprintf(tmp, sizeof tmp, "%s/.texpack-import", mods);
    plat_file_mkdir_p(mods);
    remove_tree(tmp);   // what an import cut short left
    // Room for the unpacked pack: the archive's textures are compressed already, so it unpacks to about its own size.
    int64_t size = plat_file_size(archive);
    uint64_t free_bytes = 0, total = 0;
    if (size > 0 && plat_fs_space(mods, &free_bytes, &total) && free_bytes < (uint64_t)size + (uint64_t)size / 4) {
        snprintf(err, sizeof err, "%llu MB free in the mods folder's drive, about %llu MB needed",
                 (unsigned long long)(free_bytes >> 20), (unsigned long long)(((uint64_t)size + (uint64_t)size / 4) >> 20));
        goto fail;
    }
    if (plat_fs_mkdir(tmp) != PLAT_FS_OK) {
        snprintf(err, sizeof err, "cannot make %s", tmp);
        goto fail;
    }
    rt_log("texpacks: unpacking %s (%lld MB) into %s", archive, (long long)(size >> 20), tmp);
    if (!plat_unpack(archive, tmp, err, sizeof err)) goto fail;
    Find f = {.best = -1};
    find_root(tmp, 0, &f);
    if (f.best < 0) {
        snprintf(err, sizeof err, "the archive has no romfs folder; it is not a texture pack the port can use");
        goto fail;
    }
    if (plat_fs_rename(f.found, dest, 1) != PLAT_FS_OK) {
        snprintf(err, sizeof err, "cannot move %s to %s", f.found, dest);
        goto fail;
    }
    remove_tree(tmp);
    rt_log("texpacks: %s unpacked to %s; it loads at the next start", archive, dest);
    set_state(TEXPACKS_DONE, "%s", base_name(dest), NULL);
    free(archive);
    return;
fail:
    remove_tree(tmp);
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

void texpacks_import_file(const char *path) {
    plat_mutex_lock(&lock);
    int busy = state == TEXPACKS_PICKING || state == TEXPACKS_UNPACKING;
    plat_mutex_unlock(&lock);
    if (!busy) picked(path, NULL);
}

void texpacks_import_start(const char *type_name) {
    plat_mutex_lock(&lock);
    int busy = state == TEXPACKS_PICKING || state == TEXPACKS_UNPACKING;
    if (!busy) state = TEXPACKS_PICKING;
    plat_mutex_unlock(&lock);
    if (busy) return;
    file_pick("", type_name, "zip;7z;rar", picked, NULL);
}
