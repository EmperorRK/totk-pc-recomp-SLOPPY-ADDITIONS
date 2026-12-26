// The files of the player's mods (mods.c lists the mods): every file below a switched-on mod's RomFS root is served, by
// its name in the RomFS. They are known by size and times alone; hashing a texture pack would take longer than the start.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "fs_mount.h"
#include "host.h"
#include "mods.h"
#include "rom_files.h"
#include "rom_start.h"

// ---- the mark for a wrong listing
// A folder listing gives each file's size and times, so a start needs not open thousands of files. NTFS refreshes them for
// a hard link only when the file is written through that name: a texture pack linked to another copy (texpacks.c) keeps the
// old ones after the other is written. romfs_open finds out, and this mark makes the next start open them all.
static void mark_path(char *out, size_t cap) {
    char dir[ROM_DIR];
    rom_install_dir(dir);
    snprintf(out, cap, "%s/build-cache/mod-scan-opens", dir);
}

void rom_mods_listing_wrong(const char *path) {
    char mark[2200];
    mark_path(mark, sizeof mark);
    plat_file_write(mark, "1", 1);
    rt_log("mods: the folder listing gave %s another size or time than the file has; the next start opens every mod file "
           "(%s)", path, mark);
}

// ---- finding the files
typedef struct { OverlayList *list; const Overlay *owner; ModInfo *mod; int open_all; const char *dir, *rel; } Walk;

// A name such as Event.Product.110.byml.zs belongs to one game version.
static int names_a_version(const char *name) {
    const char *p = name;
    while ((p = strstr(p, ".Product."))) {
        p += 9;
        if (*p >= '0' && *p <= '9') return 1;
    }
    return 0;
}

static int walk(const Walk *w);

static int found(const char *leaf, int kind, const PlatFileId *id, void *ctx) {
    const Walk *w = ctx;
    char path[4200], name[4200];
    if (snprintf(path, sizeof path, "%s/%s", w->dir, leaf) >= (int)sizeof path ||
        snprintf(name, sizeof name, "%s%s%s", w->rel, *w->rel ? "/" : "", leaf) >= (int)sizeof name) {
        rt_log("mods: %s: path too long under %s; left out", w->mod->name, w->dir);
        return 1;
    }
    if (kind == PLAT_FS_DIR) {
        Walk in = *w;
        in.dir = path, in.rel = name;
        return walk(&in);
    }
    if (kind != PLAT_FS_FILE) return 1;
    if (!fs_path_ok(name)) {
        rt_log("mods: %s: %s is not a RomFS path; left out", w->mod->name, name);
        return 1;
    }
    Overlay o = *w->owner;
    o.file = rom_find_any_case(&rom, name);
    if (o.file == ROM_NONE && names_a_version(name)) {
        w->mod->other_version++;
        // The game never opens another version's size table, but its entries for this mod's files count. Every other such
        // file is served by its own name, as a console would: 1.4.3 opens Pack_MasterSword.Product.110.bars.zs, which its
        // RomFS lacks, and a sound mod may ship just that.
        if (!strncmp(name, "System/Resource/ResourceSizeTable.", 34) && rom_ends(name, ".rsizetable.zs")) {
            rom_sizes_shipped(path, o.mod, 1);
            return 1;
        }
    }
    o.listed = id && !w->open_all;
    if (o.listed) {
        o.id = *id;
    } else if (!rom_stamp(path, &o.id)) {
        rt_log("mods: %s: cannot open %s; left out", w->mod->name, path);
        return 1;
    }
    o.name = o.file == ROM_NONE ? name : rom_file(&rom, o.file).name;
    o.path = path;
    overlay_add(w->list, &o);
    return 1;
}

static int walk(const Walk *w) {
    int err = plat_fs_list_ids(w->dir, found, (void *)w);
    if (err) rt_log("mods: %s: cannot list all of %s (error %d); files may be missing", w->mod->name, w->dir, err);
    return 1;
}

static int serves_files(const ModInfo *m) { return m->enabled && m->kind & MOD_ROMFS && m->problem == MOD_OK; }
static int patch_serves(const ModPatch *p) { return p->state == MOD_PATCH_ON && !p->idle && !p->code; }

// ---- HD texture packs under the other mods
// A texture pack (a mod whose own HeapDef grows TextureHeap, texpacks.h) upscales the game's own textures. A mod that
// ships a texture of its own made its models for that texture, so the mod's wins: packs rank below every other mod
// (FROM_TEXTURES), and a pack gives up every file of a texture another mod ships any file of. A texture is one name under
// TexToGo/ with all its parts: <name>.txtg and <name>.<n>.txtg. Per file is not enough: ZGW ships some armor textures as
// <name>.0.txtg to <name>.15.txtg only, and the 4K HDPacks pack ships <name>.txtg only, so no file name clashes, the game
// reads ZGW's parts beside the pack's 4K base and draws the armor magenta. Measured with ZGW 1.0.8 and HDPacks' 4K pack
// v1.0 on 1.2.1: with the pack on top, the weapon strip hangs on "Please wait..." (and 2 of 4 starts never reached the
// world); with ZGW on top but per file, the armor is magenta.
static int is_texpack(int k) { return mods_at(k)->texture_grow_kib != 0; }

// The texture a file belongs to: its path without ".txtg" and the part number. 0 when it is none.
static int texture_of(const char *name, char *out, size_t cap) {
    size_t n = strlen(name);
    if (strncasecmp(name, "TexToGo/", 8) || n < 14 || strcasecmp(name + n - 5, ".txtg") || n - 5 >= cap) return 0;
    snprintf(out, cap, "%.*s", (int)(n - 5), name);
    char *dot = strrchr(out + 9, '.');
    if (dot && dot[1] && !dot[1 + strspn(dot + 1, "0123456789")]) *dot = 0;
    return 1;
}

typedef struct { char *texture; const Overlay *by; } Texture;
typedef struct { Texture *at; size_t n; uint32_t *given; } Textures;

static int by_name(const void *a, const void *b) {
    return strcasecmp(((const Texture *)a)->texture, ((const Texture *)b)->texture);
}
static int strongest_first(const void *a, const void *b) {
    const Texture *x = a, *y = b;
    int c = by_name(a, b);
    return c ? c : overlay_beats(y->by, x->by) - overlay_beats(x->by, y->by);
}

// The mod that keeps the texture of pack file o; -1 when o may stay.
static int texture_taken(const Textures *t, const Overlay *o) {
    char name[512];
    if (o->from != FROM_TEXTURES || !texture_of(o->name, name, sizeof name)) return -1;
    const Texture *keeps = bsearch(&(Texture){name}, t->at, t->n, sizeof *t->at, by_name);
    return keeps && keeps->by->mod != o->mod ? keeps->by->mod : -1;
}

typedef struct { const Overlay *first; const int *taken; } Taken;   // taken: per entry of the list, texture_taken
static int stays(const Overlay *o, void *ctx) {
    const Taken *t = ctx;
    return t->taken[o - t->first] < 0;
}

static void texpacks_yield(OverlayList *l) {
    int any = 0;
    for (int k = 0; k < mods_count(); k++) any |= is_texpack(k) && serves_files(mods_at(k));
    if (!any || !l->n) return;
    Textures t = {malloc(l->n * sizeof *t.at), 0, calloc((size_t)mods_count(), sizeof *t.given)};
    int *taken = malloc(l->n * sizeof *taken);
    rom_need(t.at && t.given && taken, "texture pack lists");
    char name[512];
    for (size_t k = 0; k < l->n; k++)
        if (texture_of(l->at[k].name, name, sizeof name)) {
            t.at[t.n] = (Texture){strdup(name), &l->at[k]};
            rom_need(t.at[t.n++].texture != NULL, "texture name");
        }
    if (t.n) qsort(t.at, t.n, sizeof *t.at, strongest_first);
    size_t kept = 0;   // one mod per texture: two packs must not give parts of the same one either
    for (size_t k = 0; k < t.n; k++) {
        if (kept && !by_name(&t.at[kept - 1], &t.at[k])) free(t.at[k].texture);
        else t.at[kept++] = t.at[k];
    }
    t.n = kept;
    for (size_t k = 0; k < l->n; k++) {
        const Overlay *o = &l->at[k];
        if ((taken[k] = texture_taken(&t, o)) < 0) continue;
        ModInfo *m = mods_at(o->mod);
        m->overridden++, t.given[o->mod]++;
        mods_conflict(mods_at(taken[k])->id, m->id, MOD_PART_FILES, 1);
    }
    overlay_filter(l, stays, &(Taken){l->at, taken});
    for (int k = 0; k < mods_count(); k++)
        if (t.given[k])
            rt_log("mods: %s: a texture pack: %u texture files left to the mods that ship those textures", mods_at(k)->name,
                   t.given[k]);
    for (size_t k = 0; k < t.n; k++) free(t.at[k].texture);
    free(t.at), free(t.given), free(taken);
}

void rom_mods_find(OverlayList *l) {
    mods_scan();
    const char *merged = mods_merged_romfs();
    int holds_merged = mods_merged_owner_index();
    char mark[2200];
    mark_path(mark, sizeof mark);
    int open_all = plat_file_exists(mark);
    if (open_all) rt_log("mods: %s is there: every mod file is opened for its identity", mark);
    for (int k = 0; k < mods_count(); k++) {
        ModInfo *m = mods_at(k);
        Overlay o = {.from = is_texpack(k) ? FROM_TEXTURES : FROM_MOD, .mod = k, .part = PART_OWN};
        Walk w = {l, &o, m, open_all, m->romfs, ""};
        // A mod whose code waits for a rebuild stays out as a whole: half of it is worse than none. An archive's root is
        // the folder the setup prepared (mods.c).
        if (serves_files(m)) walk(&w);
        // What several archives write differently, merged from them all, goes under the topmost.
        if (k == holds_merged && *merged) o.part = PART_MERGED, w.dir = merged, walk(&w);
        for (int p = 0; serves_files(m) && p < m->patch_count; p++)
            if (patch_serves(&m->patches[p])) o.part = PART_PATCH + p, w.dir = m->patches[p].romfs, walk(&w);
    }
    rom_fold_done(&rom);
    texpacks_yield(l);
}

// ---- who wins
const char *rom_owner(const Overlay *o) {
    return o->mod >= 0 ? mods_at(o->mod)->name : o->from == FROM_LIST ? "romfs_mods" : "the port's patches";
}

static ModPatch *patch_of(const Overlay *o) {
    return o->mod >= 0 && o->part >= PART_PATCH ? &mods_at(o->mod)->patches[o->part - PART_PATCH] : NULL;
}

static void beaten(const Overlay *o, const Overlay *by) {
    ModPatch *mine = patch_of(o), *theirs = patch_of(by);
    if (o->mod < 0) {
        if (by->mod >= 0)
            rt_log("RomFS overlay: %s from mod %s replaces the one of %s", o->name, rom_owner(by), rom_owner(o));
        return;
    }
    ModInfo *m = mods_at(o->mod);
    if (mine && by->mod == o->mod) {   // whole files are served, never two patches in one
        mine->lost++;
        rt_log("mods: %s: patches %s and %s both change %s; %s's is used", m->name, theirs->id, mine->id, o->name, theirs->id);
    } else if (by->part == PART_MERGED) {
        m->merged++;   // it is in the merged file
    } else if (by->mod != o->mod) {
        m->overridden++;
        if (by->mod >= 0) mods_conflict(mods_at(by->mod)->id, m->id, MOD_PART_FILES, 1);
    } else if (!theirs) {   // on a system that tells the cases apart
        rt_log("mods: %s: %s is there in two spellings; %s is used", m->name, o->name, by->path);
    }
}

void rom_mods_settle(void) {
    overlay_contest(&overlays, beaten);
    for (size_t k = 0; k < overlays.n; k++) {
        const Overlay *o = &overlays.at[k];
        ModPatch *p = patch_of(o);
        if (p) p->served++;
        if (o->mod < 0 || o->part == PART_MERGED) continue;   // each archive that has the file counted it as merged
        if (o->file == ROM_NONE) mods_at(o->mod)->added++;
        else mods_at(o->mod)->replaced++;
    }
    for (int k = 0; k < mods_count(); k++) {
        const ModInfo *m = mods_at(k);
        if (!serves_files(m)) continue;
        rt_log("mods: %s: %u files served (%u replaced, %u added), %u merged with other archives, %u overridden, %u for "
               "another game version", m->name, m->replaced + m->added, m->replaced, m->added, m->merged, m->overridden,
               m->other_version);
        for (int p = 0; p < m->patch_count; p++)
            if (patch_serves(&m->patches[p]))
                rt_log("mods: %s: its patch %s serves %u files, %u more left to its other patches", m->name,
                       m->patches[p].id, m->patches[p].served, m->patches[p].lost);
    }
    mods_conflicts_log(MOD_PART_FILES);
}
