// The mod list: which mods lie in the mods folder, in what order they count and which are switched on (mods.h).
//
// The folder is read once, when the game starts. Each entry becomes a row, also one that the port can do nothing with:
// its row says why, in the menu and in the log, and the game starts without it. The settings hold the rest, as names with
// '|' between them, a character that no Windows file name has: TOTK_MODS_ORDER, the top one first (what it does not name
// comes below, by name), TOTK_MODS_DISABLED, and TOTK_MODS_NO_CODE for the mods that are used without their code.
// TOTK_MODS_WITHOUT_CODE = 1 stands for the latter on all of them.
//
// The menu changes the rows and the settings. The running game keeps to what they were at the start, which each row
// remembers too.
#include <ctype.h>
#include <limits.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "cfg.h"
#include "host.h"
#include "mods_list.h"
#include "platform/platform.h"
#include "texpacks.h"

enum { MODS_MAX = 512 };

ModList mod_list;
static char folder[2048];
static int read_already;
static struct { ModConflict *at; int n, cap; } conflicts;

// Whether the mods named ZGW were on when the game started; the menu moves rows while other threads ask
enum { ZGW_NO_ROW, ZGW_OFF, ZGW_ON };
static _Atomic int zgw_at_start;

// ---- names and paths
int mods_ends(const char *s, const char *tail) {
    size_t all = strlen(s), n = strlen(tail);
    return all >= n && !strcasecmp(s + all - n, tail);
}

// The place of name among those of list, from 0; -1 when it is not there
static int place_in(const char *list, const char *name) {
    size_t n = strlen(name);
    for (int place = 0; list && *list; place++) {
        size_t len = strcspn(list, "|");
        if (len == n && !strncmp(list, name, n)) return place;
        list += len + (list[len] == '|');
    }
    return -1;
}

int mods_listed(const char *list, const char *name) { return place_in(list, name) >= 0; }

int mods_beside_exe(char *out, size_t cap, const char *rel) {
    if (!plat_exe_path(out, cap)) return 0;
    char *end = plat_last_sep(out);
    if (!end) return 0;
    size_t left = cap - (size_t)(end - out);
    return snprintf(end, left, "/%s", rel) < (int)left;
}

// Mods come as emulators take them, or packed for the console's Atmosphere
int mods_find_part(const char *mod, const char *part, char *out, size_t cap) {
#define TITLE "0100F2C0115B6000"
    static const char *const above[] = {"", "atmosphere/contents/" TITLE "/", "contents/" TITLE "/", TITLE "/"};
    for (int i = 0; i < 4; i++)
        if (snprintf(out, cap, "%s/%s%s", mod, above[i], part) < (int)cap && plat_dir_exists(out)) return 1;
    out[0] = 0;
    return 0;
}

int mods_find_romfs(const char *mod, char *out, size_t cap) {
    // RomFS is how HDPacks spells it, which counts on Linux; romfslite is TKMM's export past Atmosphere
    return mods_find_part(mod, "romfs", out, cap) || mods_find_part(mod, "RomFS", out, cap) ||
           mods_find_part(mod, "romfslite", out, cap);
}

const char *mods_dir(void) { return folder; }

static int find_folder(char *out, size_t cap) {
    const char *set = cfg_get("TOTK_MODS_DIR");
    return set && *set ? snprintf(out, cap, "%s", set) < (int)cap : mods_beside_exe(out, cap, "mods");
}

// ---- reading the folder
typedef struct { char path[4300]; size_t len; int found; } Tree;

static int first_file(const char *name, int kind, uint64_t size, void *ctx) {
    Tree *t = ctx;
    (void)size;
    size_t was = t->len, left = sizeof t->path - was;
    int n = snprintf(t->path + was, left, "/%s", name);
    if (kind == PLAT_FS_FILE) t->found = 1;
    if (kind == PLAT_FS_DIR && n < (int)left) {
        t->len += (size_t)n;
        plat_fs_list(t->path, first_file, t);
        t->len = was;
    }
    t->path[was] = 0;
    return !t->found;
}

static int holds_files(const char *path) {
    Tree t = {.found = 0};
    t.len = (size_t)snprintf(t.path, sizeof t.path, "%s", path);
    plat_fs_list(t.path, first_file, &t);
    return t.found;
}

static int cheat_file(const char *name, int kind, uint64_t size, void *kinds) {
    (void)size;
    if (kind != PLAT_FS_FILE || !mods_ends(name, ".txt")) return 1;
    *(int *)kinds |= MOD_CHEATS;
    return 0;
}

// What the port makes of a mod. Files that go with code which cannot run may do harm without it, so such a mod is left
// out as a whole. Used without its code it gives what it has besides, and it must have something.
static ModProblem judge(const ModInfo *m) {
    int files = m->kind & (MOD_ROMFS | MOD_CHEATS), rest = files || m->nsets || m->ndata;
    int beside_module = files || m->kind & MOD_EXEFS || m->nplugins;   // each plugin is built or refused by itself
    if (strchr(m->name, '|')) return MOD_BAD_NAME;
    if (m->code[0] && !(m->without_code && beside_module)) return MOD_PLUGIN;
    if (m->unsupported && !(m->without_code && rest)) return MOD_EXEFS_UNSUPPORTED;
    if (m->pending) return MOD_EXEFS_LATER;
    if (rest) return MOD_OK;
    return m->kind & MOD_EXEFS ? MOD_EXEFS_OTHER : MOD_EMPTY;
}

void mods_read_parts(ModInfo *m, const char *path) {
    if (m->cheats[0]) plat_fs_list(m->cheats, cheat_file, &m->kind);
    mods_read_code(m, path);
    m->problem = judge(m);
}

// Whether path holds TKMM's split export, or a join of its parts that was stopped (installer/romfslite.py PARTS_NAMES,
// JOINING). TKMM writes a big merge such as ZGW as RomfsLiteEX/TKMM001, TKMM002, ... for the Switch plugins that read it.
static int split_export(const char *path) {
    static const char *const names[] = {"RomfsLiteEX", "RomfsliteEX", "romfs.joining"};
    char at[2048];
    for (size_t i = 0; i < sizeof names / sizeof *names; i++)
        if (mods_find_part(path, names[i], at, sizeof at)) return 1;
    return 0;
}

static void read_mod(ModInfo *m, const char *path) {
    if (split_export(path)) {   // a romfs folder beside the parts is an older export, or half of them
        m->kind = MOD_ROMFS;
        m->problem = strchr(m->name, '|') ? MOD_BAD_NAME : MOD_PARTS_LATER;
        return;
    }
    if (mods_find_romfs(path, m->romfs, sizeof m->romfs) && holds_files(m->romfs)) m->kind |= MOD_ROMFS;
    mods_find_part(path, "exefs", m->exefs, sizeof m->exefs);
    mods_find_part(path, "cheats", m->cheats, sizeof m->cheats);
    mods_read_parts(m, path);
}

static int read_entry(const char *name, int kind, uint64_t size, void *ctx) {
    (void)ctx;
    int archive = kind == PLAT_FS_FILE && mods_ends(name, ".tkcl");
    int packed = kind == PLAT_FS_FILE && (mods_ends(name, ".zip") || mods_ends(name, ".7z") || mods_ends(name, ".rar"));
    char path[2100];
    if ((kind != PLAT_FS_DIR && !archive && !packed) || texpacks_staging(name)) return 1;
    if (mod_list.n == MODS_MAX) {
        rt_log("mods: more than %d entries in %s; the rest are left out", MODS_MAX, folder);
        return 0;
    }
    ModInfo *m = &mod_list.at[mod_list.n];
    *m = (ModInfo){.id = mod_list.n};
    if (snprintf(m->name, sizeof m->name, "%s", name) >= (int)sizeof m->name ||
        snprintf(path, sizeof path, "%s/%s", folder, name) >= (int)sizeof path) {
        rt_log("mods: %s: name too long, left out", name);
        return 1;
    }
    mod_list.n++;
    m->enabled = !mods_listed(cfg_get("TOTK_MODS_DISABLED"), name);
    m->no_code = mods_listed(cfg_get("TOTK_MODS_NO_CODE"), name);
    m->without_code = m->no_code || cfg_bool("TOTK_MODS_WITHOUT_CODE");
    if (packed) {
        m->problem = MOD_PACKED;   // a row for the advice to unpack it
    } else if (archive) {
        m->kind = MOD_ARCHIVE;
        m->archive_size = size;
        m->problem = strchr(name, '|') ? MOD_BAD_NAME : MOD_MERGE_LATER;   // mods_merge_resolve looks further
    } else {
        read_mod(m, path);
    }
    return 1;
}

// ---- the start
static const char *verdict(ModProblem p) {
    switch (p) {
    case MOD_OK: break;
    case MOD_EMPTY: return "empty";
    case MOD_PLUGIN:
        return "has a code module (subsdk or main) that the port cannot run; the whole mod stays off (switched to \"use "
               "without its code\", the rest of it is used)";
    case MOD_EXEFS_LATER: return "its ExeFS patches have to be built into the game first; the whole mod stays off until then";
    case MOD_EXEFS_UNSUPPORTED:
        return "has an ExeFS patch file that the port cannot apply; the whole mod stays off (switched to \"use without its "
               "code\", the rest of it is used)";
    case MOD_EXEFS_OTHER: return "its ExeFS patches belong to another version of the game";
    case MOD_BAD_NAME: return "has a '|' in its folder name, which divides the names in the settings; rename the folder";
    case MOD_MERGE_LATER: return "archive waits for a mod merge; the whole mod stays off until merged";
    case MOD_PARTS_LATER:
        return "TKMM's split export (RomfsLiteEX) waits for the setup, which joins its parts; the whole mod stays off";
    case MOD_PACKED: return "a packed archive; unpack it into its own folder in the mods folder";
    }
    return "ok";
}

// installer/companion/mods.py LOG_LINE reads the first of these lines
static void log_mod(const ModInfo *m) {
    static const struct { int kind; const char *text; } parts[] = {
        {MOD_ROMFS, " romfs"}, {MOD_EXEFS, " exefs"}, {MOD_SUBSDK, " subsdk"}, {MOD_CHEATS, " cheats"}};
    char has[64] = "";
    for (int i = 0; i < 4; i++) if (m->kind & parts[i].kind) strcat(has, parts[i].text);
    rt_log("mods: %s: %s,%s, %s%s%s", m->name, m->enabled ? "on" : "off", m->kind ? has : " no files", verdict(m->problem),
           m->note[0] ? ": " : "", m->note);
    if (m->code[0] && m->problem != MOD_PLUGIN)
        rt_log("mods: %s: used without its code: its code module (%s) does not load; the rest of the mod is used", m->name,
               m->code);
    if (m->unsupported && m->problem != MOD_EXEFS_UNSUPPORTED)
        rt_log("mods: %s: used without its code: %u ExeFS patch files the port cannot apply are left out (%s); the rest of "
               "the mod is used", m->name, m->unsupported, m->note);
}

static int by_place(const void *a, const void *b) {
    const ModInfo *x = a, *y = b;
    return x->start_place != y->start_place ? (x->start_place < y->start_place ? -1 : 1) : strcmp(x->name, y->name);
}

void mods_scan(void) {
    if (read_already) return;
    read_already = 1;
    if (!find_folder(folder, sizeof folder)) return;
    if (!plat_dir_exists(folder)) {
        rt_log("mods: no folder %s", folder);
        return;
    }
    if (!(mod_list.at = calloc(MODS_MAX, sizeof *mod_list.at))) return;
    plat_fs_list(folder, read_entry, NULL);
    for (ModInfo *m = mod_list.at; m < mod_list.at + mod_list.n; m++) {
        m->start_place = place_in(cfg_get("TOTK_MODS_ORDER"), m->name);
        if (m->start_place < 0) m->start_place = INT_MAX;
    }
    qsort(mod_list.at, (size_t)mod_list.n, sizeof *mod_list.at, by_place);
    for (int i = 0; i < mod_list.n; i++) {   // before the rest asks about the start
        ModInfo *m = &mod_list.at[i];
        m->start_place = i, m->start_enabled = m->enabled, m->start_no_code = m->no_code;
    }
    mods_merge_resolve();
    mods_patches_find();
    int zgw = ZGW_NO_ROW;
    for (ModInfo *m = mod_list.at; m < mod_list.at + mod_list.n; m++) {
        if (m->romfs[0]) {
            m->texture_grow_kib = texpacks_inspect(m->romfs, &m->hdpack_4k);
            m->textures_only = m->kind == MOD_ROMFS && texpacks_only(m->romfs);
        }
        if (mods_zgw_name(m->name) && zgw != ZGW_ON) zgw = m->enabled ? ZGW_ON : ZGW_OFF;
        log_mod(m);
    }
    rt_log("mods: %d folders in %s", mod_list.n, folder);
    zgw_at_start = zgw;
}

void mods_rescan(void) {
    mods_patches_reset();
    mods_merge_reset();
    free(mod_list.at);
    mod_list = (ModList){0};
    conflicts.n = 0;
    read_already = 0;
}

// "ZGW", alone or with something after it ("ZGW-1.0.8.tkcl", "ZGW 1.0.8")
int mods_zgw_name(const char *name) { return !strncasecmp(name, "ZGW", 3) && !isalnum((unsigned char)name[3]); }

int mods_zgw_on(void) {
    // One that is on is enough: an unpacked ZGW may lie switched off beside its archive. Merged into another archive ZGW
    // has no row, and the heap policy built in from its plugin tells.
    int zgw = zgw_at_start;
    return zgw == ZGW_NO_ROW ? plugins_has_zgw_heap() : zgw == ZGW_ON;
}

typedef struct { const char *in; void (*cb)(const char *name, const char *romfs, void *ctx); void *ctx; } Peek;

static int peek_entry(const char *name, int kind, uint64_t size, void *ctx) {
    const Peek *peek = ctx;
    char path[2100], romfs[2048];
    (void)size;
    if (kind == PLAT_FS_DIR && !texpacks_staging(name) && !mods_listed(cfg_get("TOTK_MODS_DISABLED"), name) &&
        snprintf(path, sizeof path, "%s/%s", peek->in, name) < (int)sizeof path && mods_find_romfs(path, romfs, sizeof romfs))
        peek->cb(name, romfs, peek->ctx);
    return 1;
}

void mods_peek_romfs(void (*cb)(const char *name, const char *romfs, void *ctx), void *ctx) {
    char in[2048];
    if (find_folder(in, sizeof in) && plat_dir_exists(in)) plat_fs_list(in, peek_entry, &(Peek){in, cb, ctx});
    mods_merge_peek(cb, ctx);
}

// ---- the rows
int mods_count(void) { return mod_list.n; }
ModInfo *mods_at(int i) { return i >= 0 && i < mod_list.n ? &mod_list.at[i] : NULL; }

const ModInfo *mods_by_id(int id) {
    const ModInfo *m = mod_list.at, *end = m + mod_list.n;
    while (m < end && m->id != id) m++;
    return m < end ? m : NULL;
}

// ---- what two mods both change
void mods_conflict(int winner, int loser, ModPart part, uint32_t count) {
    for (ModConflict *c = conflicts.at; c < conflicts.at + conflicts.n; c++)
        if (c->winner == winner && c->loser == loser && c->part == part) {
            c->count += count;
            return;
        }
    if (conflicts.n == conflicts.cap) {
        int cap = conflicts.cap ? 2 * conflicts.cap : 64;
        ModConflict *more = realloc(conflicts.at, (size_t)cap * sizeof *more);
        if (!more) return;   // it goes unshown
        conflicts.at = more, conflicts.cap = cap;
    }
    conflicts.at[conflicts.n++] = (ModConflict){winner, loser, part, count};
}

void mods_conflicts_forget(ModPart part) {
    int kept = 0;
    for (int i = 0; i < conflicts.n; i++)
        if (conflicts.at[i].part != part) conflicts.at[kept++] = conflicts.at[i];
    conflicts.n = kept;
}

int mods_conflict_count(void) { return conflicts.n; }
const ModConflict *mods_conflict_at(int i) { return i >= 0 && i < conflicts.n ? &conflicts.at[i] : NULL; }

void mods_conflicts_log(ModPart part) {
    const char *what = part == MOD_PART_FILES ? "files" : part == MOD_PART_DATA ? "bytes of main's data" : "code sites";
    for (int i = 0; i < conflicts.n; i++) {
        const ModConflict c = conflicts.at[i];
        const ModInfo *over = mods_by_id(c.winner), *under = mods_by_id(c.loser);
        if (c.part != part || !over || !under) continue;
        rt_log("mods: %s: overrides %s at %u %s", over->name, under->name, c.count, what);
        rt_log("mods: %s: %u %s overridden by %s", under->name, c.count, what, over->name);
    }
}

// ---- changes from the menu, for the next start
typedef struct { char *text; size_t n, cap; int failed; } Names;

static void name_add(Names *l, const char *name) {
    size_t n = strlen(name), need = l->n + n + 2;
    if (need > l->cap) {
        size_t cap = 2 * need + 256;
        char *more = realloc(l->text, cap);
        if (!more) {
            l->failed = 1;
            return;
        }
        l->text = more, l->cap = cap;
    }
    if (l->n) l->text[l->n++] = '|';
    memcpy(l->text + l->n, name, n + 1);
    l->n += n;
}

void mods_write_keys(void) {
    enum { ORDER, OFF, NO_CODE, PATCHES_OFF, PATCHES_ON, KEYS };
    static const char *const keys[KEYS] = {"TOTK_MODS_ORDER", "TOTK_MODS_DISABLED", "TOTK_MODS_NO_CODE",
                                           "TOTK_MOD_PATCHES_OFF", "TOTK_MOD_PATCHES_ON"};
    Names lists[KEYS] = {0};
    int failed = 0;
    if (cfg_from_env("TOTK_MODS_DISABLED")) return;   // the companion's safe start: every mod off, for this run only
    for (const ModInfo *m = mod_list.at; m < mod_list.at + mod_list.n; m++) {
        if (m->problem == MOD_BAD_NAME) continue;   // it would read as two names
        name_add(&lists[ORDER], m->name);
        if (!m->enabled) name_add(&lists[OFF], m->name);
        if (m->no_code) name_add(&lists[NO_CODE], m->name);
        for (int k = 0; k < m->patch_count; k++) {   // only what differs from its default
            const ModPatch *p = &m->patches[k];
            if (p->want == p->default_off) name_add(&lists[p->want ? PATCHES_ON : PATCHES_OFF], p->id);
        }
    }
    for (int k = 0; k < KEYS; k++) failed |= lists[k].failed;
    for (int k = 0; k < KEYS; k++) {
        if (!failed) cfg_set(keys[k], lists[k].text ? lists[k].text : "");
        free(lists[k].text);
    }
}

void mods_set_enabled(int i, int on) {
    ModInfo *m = mods_at(i);
    if (m) m->enabled = !!on, mods_write_keys();
}

void mods_set_no_code(int i, int on) {
    ModInfo *m = mods_at(i);
    if (m) m->no_code = !!on, mods_write_keys();
}

void mods_move(int i, int delta) {
    ModInfo *from = mods_at(i), *to = mods_at(i + delta);
    if (!from || !to || from == to) return;
    ModInfo moved = *from;
    *from = *to, *to = moved;
    mods_write_keys();
}

int mods_changed(void) {
    if (mods_options_changed()) return 1;
    for (int i = 0; i < mod_list.n; i++) {
        const ModInfo *m = &mod_list.at[i];
        if (m->start_place != i || m->start_enabled != m->enabled || m->start_no_code != m->no_code) return 1;
        for (int k = 0; k < m->patch_count; k++)
            if (!m->patches[k].code && m->patches[k].state != m->patches[k].start_state) return 1;
    }
    return 0;
}
