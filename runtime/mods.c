// Player mods: the scan of the mods folder, its order and switches (mods.h).
//
// One subfolder per mod, as emulators take them. The RomFS root is the first of <mod>/romfs, <mod>/romfslite (TKMM's
// name for it when it bypasses Atmosphere's RomFS build), <mod>/atmosphere/contents/<title>/romfs,
// <mod>/contents/<title>/romfs and <mod>/<title>/romfs that exists; the ExeFS and cheats folders likewise. A mod is
// listed whatever it holds; what the port cannot use is its problem, shown in the menu and logged, and never stops the
// start. romfs.c serves the RomFS files of the enabled mods, the top one winning a path.
//
// The order and the switches are totk.ini keys (cfg.c): TOTK_MODS_ORDER lists names top first, separated by '|' (a
// Windows file name cannot hold '|'; a folder whose name does on Linux is listed as unusable); a folder it does not name
// goes below the named ones, by name. TOTK_MODS_DISABLED lists the switched-off names. The menu changes the list in
// place and writes both keys; the scan's state is kept to tell the menu a restart is due. TOTK_MODS_NO_CODE lists the
// mods used without their code part (their switch "use without its code"; TOTK_MODS_WITHOUT_CODE = 1 is that switch on
// for every mod).
//
// The order decides every conflict, top mod winning: romfs.c serves the top mod's file, mods_exefs_apply stores the
// top mod's data bytes last and ranks each mod's patch sets by its position (rt_patch_rank), so at a code site several
// mods patch the top one's code runs (patches.c rt_patch_picks). What a mod won or lost goes into one conflict table
// (mods_conflict), which the menu and the log read.
//
// ExeFS patch files: an .ips or .pchtxt file in the exefs folder or in atmosphere/exefs_patches/<name>/ is for the game
// when its build id is main's (an IPS file's name, a pchtxt file's @nsobid line); others are another version's and
// counted. The setup builds every mod's files into patch sets and writes build-cache/exefs.status next to totk.exe
// (tools/exefs_patches.py has the format): a file whose line is missing or has another content hash waits for the
// rebuild at start (cheats.c), and its mod stays off until then. A file's writes into main's data (.rodata, .data,
// .bss) are lines of build-cache/exefs.data, stored into the loaded main before the game runs (mods_exefs_data), as
// emulators apply a patch file to the module before its dynamic linker runs.
//
// Code modules: an exefs/subsdk* file is a plugin that patches main from its own start-up on the Switch (exlaunch).
// The setup builds it in (tools/exefs_plugins.py, after the design in #845 by itaskaev2) and writes its line into
// build-cache/plugins.status (the format of exefs.status): `plugin`, its patch set mod_<hash> holds its hook sites and
// its init runs at every start (plugin_init.c); `unsupported`, the note says why the build refused it. A plugin without
// a line waits for the rebuild like an ExeFS patch file; one whose start differed from the build is listed in
// build-cache/plugins.stale (mods_plugin_off) and waits for it too. A replaced exefs/main is another game code the port
// cannot load. A code module the port cannot run (ModInfo.code names them) keeps its mod off unless it is used without
// its code, which also leaves out the ExeFS patch files the port cannot apply.
//
// Mod patches: a fix the setup makes from the player's own copy of a mod (installer/steps.py; the first is ZgwSkin,
// the recomp no-cel-shading changes for ZGW's Zelda) lives beside totk.exe in mod-patches/<id>/, never in the mods folder, so no
// reorder, re-merge or mod update moves it below its mod. <id>/patch.txt names the target mod's folder (target=), the
// menu text (label=) and every file of the target it was made from (source=<RomFS path> TAB <size> TAB <SHA-256>);
// <id>/romfs holds the files. romfs.c serves them directly above the target while the target is used, the patch is
// switched on and every source file still has its size and SHA-256. A patch is on unless its id is in
// TOTK_MOD_PATCHES_OFF; one with the line default=off is off unless its id is in TOTK_MOD_PATCHES_ON. A patch.txt line when=cel_off (ZgwSkin's)
// limits it further to runs that start with cel shading off (TOTK_CEL_SHADING = 0): the game picks its files once, at
// start, so a later change of that setting moves the patch in or out at the next start. A target whose files changed (a mod
// update) keeps its own files until the setup makes the patch again: a patch made for other files is no fix for these.
// A mod can have several patches (MOD_PATCHES_MAX); the menu shows their switches under the mod, with desc= as the
// description. Where two give the same file, the one with the higher order= (then the later folder name) serves it, and
// romfs.c logs it: whole files are served, never a mix of the two.
// The port's own changes to what a mod does (ModPatch.code) stand in the same list: code built into the game instead of
// files, listed under the mod whose files show it can use them, off by default and switched at once.
#include <ctype.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <zstd.h>

#include "cfg.h"
#include "host.h"
#include "mods.h"
#include "sha256.h"
#include "ov.h"
#include "texpacks.h"
#include "platform/platform.h"

#define TITLE "0100F2C0115B6000"
#define MAX_MODS 512

static ModInfo *mods;
static int nmods;
static char dir[2048];
static char merged_romfs_path[2048];
static int merged_owner_idx = -1;
static int merged_pending_count;
static uint32_t merged_pending_key;
static char start_order[MAX_MODS][256];   // names in the scan's order and their switches, for mods_changed
static int start_enabled[MAX_MODS], start_no_code[MAX_MODS];
#define MAX_CONFLICTS 1024
static ModConflict conflicts[MAX_CONFLICTS];
static int nconflicts;

// 1 when a file lies anywhere under path.
static int has_file_cb(const char *name, int kind, uint64_t size, void *ctx);
static int has_file(const char *path) {
    struct { const char *path; int found; } c = {path, 0};
    plat_fs_list(path, has_file_cb, &c);
    return c.found;
}
static int has_file_cb(const char *name, int kind, uint64_t size, void *ctx) {
    (void)size;
    struct { const char *path; int found; } *c = ctx;
    if (kind == PLAT_FS_FILE) {
        c->found = 1;
    } else if (kind == PLAT_FS_DIR) {
        char sub[2100];
        if (snprintf(sub, sizeof sub, "%s/%s", c->path, name) < (int)sizeof sub) c->found = has_file(sub);
    }
    return !c->found;
}

// The first of the emulator and Atmosphere places of <mod>/<part> that is a folder, into out ("" none).
static void find_root(const char *mod, const char *part, char *out, size_t cap) {
    static const char *const forms[] = {"%s/%s", "%s/atmosphere/contents/" TITLE "/%s", "%s/contents/" TITLE "/%s",
                                        "%s/" TITLE "/%s"};
    for (size_t i = 0; i < sizeof forms / sizeof *forms; i++) {
        if (snprintf(out, cap, forms[i], mod, part) < (int)cap && plat_dir_exists(out)) return;
    }
    out[0] = 0;
}

static int ends_with_ci(const char *s, const char *tail) {
    size_t n = strlen(s), t = strlen(tail);
    return n >= t && !strcasecmp(s + n - t, tail);
}

// A code module of m the port cannot run, named in m->code.
static void code_unrun(ModInfo *m, const char *name) {
    size_t k = strlen(m->code);
    snprintf(m->code + k, sizeof m->code - k, "%s%s", k ? ", " : "", name);
}

static void plugin_file(ModInfo *m, const char *leaf);

// What the ExeFS folder holds: MOD_EXEFS for patches (.ips, .pchtxt), MOD_SUBSDK for code modules (subsdk* plugins, a
// replaced main). main.npdm alone is the process's metadata, not code: it counts as neither.
static int exefs_cb(const char *name, int kind, uint64_t size, void *ctx) {
    (void)size;
    ModInfo *m = ctx;
    if (kind != PLAT_FS_FILE) return 1;
    if (ends_with_ci(name, ".ips") || ends_with_ci(name, ".pchtxt")) {
        m->kind |= MOD_EXEFS;
    } else if (!strncasecmp(name, "subsdk", 6)) {
        m->kind |= MOD_SUBSDK;
        plugin_file(m, name);
    } else if (!strcasecmp(name, "main")) {
        m->kind |= MOD_SUBSDK;
        code_unrun(m, name);
    }
    return 1;
}

// MOD_CHEATS when the cheats folder holds an Atmosphere cheat file (<build id>.txt).
static int cheats_cb(const char *name, int kind, uint64_t size, void *ctx) {
    (void)size;
    if (kind == PLAT_FS_FILE && ends_with_ci(name, ".txt")) *(int *)ctx |= MOD_CHEATS;
    return 1;
}

// 1 when name is one of the '|'-separated names of list.
static int listed(const char *list, const char *name) {
    size_t n = strlen(name);
    for (const char *p = list; p && *p;) {
        const char *bar = strchr(p, '|');
        size_t len = bar ? (size_t)(bar - p) : strlen(p);
        if (len == n && !memcmp(p, name, n)) return 1;
        p = bar ? bar + 1 : NULL;
    }
    return 0;
}

// The position of name in the '|'-separated list, or -1.
static int list_pos(const char *list, const char *name) {
    size_t n = strlen(name);
    int k = 0;
    for (const char *p = list; p && *p; k++) {
        const char *bar = strchr(p, '|');
        size_t len = bar ? (size_t)(bar - p) : strlen(p);
        if (len == n && !memcmp(p, name, n)) return k;
        p = bar ? bar + 1 : NULL;
    }
    return -1;
}

static const char *order_list;   // TOTK_MODS_ORDER while sorting
static int by_order(const void *a, const void *b) {
    const ModInfo *x = a, *y = b;
    int px = list_pos(order_list, x->name), py = list_pos(order_list, y->name);
    if (px >= 0 && py >= 0) return px - py;
    if (px >= 0 || py >= 0) return px >= 0 ? -1 : 1;
    return strcmp(x->name, y->name);
}

static const char *problem_name(ModProblem p) {
    switch (p) {
    case MOD_EMPTY: return "empty";
    case MOD_PLUGIN:
        return "has a code module (subsdk or main), not supported; the whole mod stays off (its switch \"use without "
               "its code\" uses the rest of it)";
    case MOD_EXEFS_LATER: return "ExeFS patches wait for a rebuild of the game code; the whole mod stays off";
    case MOD_EXEFS_UNSUPPORTED:
        return "an ExeFS patch file cannot be applied; the whole mod stays off (its switch \"use without its code\" "
               "uses the rest of it)";
    case MOD_EXEFS_OTHER: return "its ExeFS patches are for another game version";
    case MOD_BAD_NAME: return "its folder name holds '|', which the order list uses; rename the folder";
    case MOD_MERGE_LATER: return "archive waits for a mod merge; the whole mod stays off until merged";
    case MOD_PARTS_LATER:
        return "TKMM's split export (RomfsLiteEX) waits for the setup, which joins its parts; the whole mod stays off";
    case MOD_PACKED: return "a packed archive; unpack it into its own folder in the mods folder";
    default: return "ok";
    }
}

// ---- ExeFS patch files

static uint32_t fnv(const void *p, size_t n) {
    uint32_t h = 0x811C9DC5u;
    for (size_t i = 0; i < n; i++) h = (h ^ ((const uint8_t *)p)[i]) * 0x01000193u;
    return h;
}

const char *mods_main_build_id(void) {
    static char bid[65];
    static int read;
    if (read) return bid;
    read = 1;
    char path[2100];
    snprintf(path, sizeof path, "%s/main", rt_config()->exefs);
    PlatFile *f = plat_file_open(path);
    uint8_t head[0x60];
    int ok = f && plat_file_pread(f, head, sizeof head, 0) == sizeof head && !memcmp(head, "NSO0", 4);
    if (f) plat_file_close(f);
    for (int i = 0; ok && i < 32; i++) snprintf(bid + 2 * i, 3, "%02x", head[0x40 + i]);
    return bid;
}

// 1 when hex (any case; trailing zeros left out or not) names main's build id; also when main's is unknown.
static int same_build(const char *hex, size_t n) {
    const char *bid = mods_main_build_id();
    if (!*bid) return 1;
    if (!n || n > 64) return 0;
    for (size_t i = 0; i < 64; i++) {
        char c = i < n ? hex[i] : '0';
        if (c >= 'A' && c <= 'F') c = (char)(c - 'A' + 'a');
        if (c != bid[i]) return 0;
    }
    return 1;
}

// build-cache/<name> next to totk.exe, read once into *text; "" when there is none (mods_probe_cache sets the text).
static char *status_text, *data_text;
static int no_stale_file;   // --probe-mods: plugins.stale stays in memory
static const char *build_cache(const char *name, char **text) {
    if (*text) return *text;
    char path[2100];
    uint64_t n = 0;
    if (plat_exe_path(path, sizeof path)) {
        char *cut = strrchr(path, '/'), *back = strrchr(path, '\\');
        if (back > cut) cut = back;
        if (cut && snprintf(cut + 1, sizeof path - (size_t)(cut + 1 - path), "build-cache/%s", name) <
                       (int)(sizeof path - (size_t)(cut + 1 - path)))
            *text = (char *)plat_file_read(path, &n);
    }
    if (!*text) *text = calloc(1, 1);
    return *text;
}

static char *plugin_status_text, *plugin_stale_text;
static const char *exefs_status(void) { return build_cache("exefs.status", &status_text); }
static const char *exefs_data(void) { return build_cache("exefs.data", &data_text); }
static const char *plugin_status(void) { return build_cache("plugins.status", &plugin_status_text); }
static const char *plugin_stale(void) { return build_cache("plugins.stale", &plugin_stale_text); }

// The line of key in a status text: its kind, built-in sets and note, NUL-terminated copies; 0 when none.
static int status_in(const char *text, const char *key, const char *content, char *kind, char *over, char *note) {
    char want[20];
    snprintf(want, sizeof want, "%s\t%s\t", key, content);
    for (const char *line = text; *line;) {
        const char *end = strchr(line, '\n');
        size_t len = end ? (size_t)(end - line) : strlen(line);
        if (len > 18 && !memcmp(line, want, 18)) {
            char copy[600];   // the line after the two hashes, without the next line
            size_t rest = len - 18;
            snprintf(copy, sizeof copy, "%.*s", (int)(rest < sizeof copy ? rest : sizeof copy - 1), line + 18);
            char *t1 = strchr(copy, '\t'), *t2 = t1 ? strchr(t1 + 1, '\t') : NULL;
            if (!t1 || !t2) return 0;
            *t1 = *t2 = 0;
            char *r = strchr(t2 + 1, '\r');
            if (r) *r = 0;
            snprintf(kind, 16, "%s", copy);
            snprintf(over, 256, "%s", strcmp(t1 + 1, "-") ? t1 + 1 : "");
            snprintf(note, 256, "%s", t2 + 1);
            return 1;
        }
        line = end ? end + 1 : line + len;
    }
    return 0;
}

static int status_line(const char *key, const char *content, char *kind, char *over, char *note) {
    return status_in(exefs_status(), key, content, kind, over, note);
}

// The reason plugins.stale gives for key and content, or NULL.
static const char *stale_reason(const char *key, const char *content, char *out, size_t cap) {
    char want[20];
    snprintf(want, sizeof want, "%s\t%s\t", key, content);
    for (const char *line = plugin_stale(); *line;) {
        const char *end = strchr(line, '\n');
        size_t len = end ? (size_t)(end - line) : strlen(line);
        if (len > 18 && !memcmp(line, want, 18)) {
            size_t n = len - 18;
            if (n && line[len - 1] == '\r') n--;
            snprintf(out, cap, "%.*s", (int)(n < cap ? n : cap - 1), line + 18);
            return out;
        }
        line = end ? end + 1 : line + len;
    }
    return NULL;
}

// One exefs/subsdk* file of m: a built plugin joins its patch sets, a refused one is code it cannot run, one the build
// lacks (or whose start differed from the build) waits for the rebuild.
static void plugin_file(ModInfo *m, const char *leaf) {
    char path[4300], rel[600];
    snprintf(path, sizeof path, "%s/%s", m->exefs, leaf);
    size_t root = strlen(dir) + 1 + strlen(m->name) + 1;   // m->exefs is <dir>/<mod>/<exefs place>
    const char *sub = (m->kind & MOD_ARCHIVE) ? "exefs" : (strlen(m->exefs) > root ? m->exefs + root : "exefs");
    snprintf(rel, sizeof rel, "%s/%s/%s", m->name, sub, leaf);
    uint64_t n = 0;
    char *data = (char *)plat_file_read(path, &n);
    if (!data) {
        rt_log("mods: %s: cannot read %s", m->name, path);
        code_unrun(m, leaf);
        return;
    }
    char key[9], content[9], kind[16], over[256], note[256], stale[256];
    snprintf(key, sizeof key, "%08X", fnv(rel, strlen(rel)));
    snprintf(content, sizeof content, "%08X", fnv(data, (size_t)n));
    free(data);
    if (!status_in(plugin_status(), key, content, kind, over, note) || stale_reason(key, content, stale, sizeof stale)) {
        m->pending++;
        m->pending_key = (m->pending_key ^ fnv(key, 8)) * 0x01000193u;
        m->pending_key = (m->pending_key ^ fnv(content, 8)) * 0x01000193u;
        return;
    }
    if (!strcmp(kind, "plugin") && m->nsets < (int)(sizeof m->sets / sizeof *m->sets) &&
        m->nplugins < (int)(sizeof m->plugin_keys / sizeof *m->plugin_keys)) {
        uint32_t k = (uint32_t)strtoul(key, NULL, 16);
        m->sets[m->nsets++] = k;
        m->plugin_keys[m->nplugins] = k;
        m->plugin_contents[m->nplugins++] = (uint32_t)strtoul(content, NULL, 16);
        const char *hooks = strstr(note, ", ");
        m->plugin_hooks += hooks ? atoi(hooks + 2) : 0;
        size_t at = strlen(m->overrides);
        if (*over) snprintf(m->overrides + at, sizeof m->overrides - at, "%s%s", at ? "," : "", over);
    } else {
        code_unrun(m, leaf);
        if (!m->plugin_note[0]) snprintf(m->plugin_note, sizeof m->plugin_note, "%s", note);
    }
    if (!m->plugin_file[0]) snprintf(m->plugin_file, sizeof m->plugin_file, "%s", leaf);
}

typedef struct {
    ModInfo *m;
    const char *folder, *rel;   // the folder listed and its path in the mod
    int unsupported;
} ExefsWalk;

// One file of an exefs folder: its build, then its status line.
static int exefs_file_cb(const char *leaf, int kind, uint64_t size, void *ctx) {
    (void)size;
    ExefsWalk *w = ctx;
    ModInfo *m = w->m;
    int ips = ends_with_ci(leaf, ".ips");
    if (kind != PLAT_FS_FILE || (!ips && !ends_with_ci(leaf, ".pchtxt"))) return 1;
    m->kind |= MOD_EXEFS;
    char path[4300], rel[600];
    snprintf(path, sizeof path, "%s/%s", w->folder, leaf);
    snprintf(rel, sizeof rel, "%s/%s/%s", m->name, w->rel, leaf);
    uint64_t n = 0;
    char *data = (char *)plat_file_read(path, &n);
    if (!data) {
        rt_log("mods: %s: cannot read %s", m->name, path);
        return 1;
    }
    int for_main;
    if (ips) {
        for_main = same_build(leaf, strlen(leaf) - 4);
    } else {
        char *id = NULL;   // after "@nsobid-" at the start of a line
        for (char *p = data; !id && p && data + n - p > 8;) {
            if (!memcmp(p, "@nsobid-", 8)) id = p + 8;
            p = memchr(p, '\n', (size_t)(data + n - p));
            if (p) p++;
        }
        size_t len = 0;
        while (id && id + len < data + n && isxdigit((unsigned char)id[len])) len++;
        for_main = id && same_build(id, len);
    }
    char key[9], content[9], kind_s[16], over[256], note[256];
    snprintf(key, sizeof key, "%08X", fnv(rel, strlen(rel)));
    snprintf(content, sizeof content, "%08X", fnv(data, (size_t)n));
    free(data);
    if (!for_main) {
        m->other_version++;
        return 1;
    }
    if (!status_line(key, content, kind_s, over, note)) {
        m->pending++;
        m->pending_key = (m->pending_key ^ fnv(key, 8)) * 0x01000193u;
        m->pending_key = (m->pending_key ^ fnv(content, 8)) * 0x01000193u;
        return 1;
    }
    if (!strcmp(kind_s, "unsupported")) {
        if (!m->unsupported) snprintf(m->note, sizeof m->note, "%s: %s", leaf, note);
        m->unsupported++;
        w->unsupported = 1;
    } else if (!strcmp(kind_s, "code") && m->nsets < (int)(sizeof m->sets / sizeof *m->sets)) {
        m->sets[m->nsets++] = (uint32_t)strtoul(key, NULL, 16);
        size_t k = strlen(m->overrides);
        if (*over) snprintf(m->overrides + k, sizeof m->overrides - k, "%s%s", k ? "," : "", over);
    } else if (!strcmp(kind_s, "data") && m->ndata < (int)(sizeof m->data / sizeof *m->data)) {
        m->data[m->ndata++] = (uint32_t)strtoul(key, NULL, 16);
    } else if (!strcmp(kind_s, "other")) {
        m->other_version++;
    }
    unsigned long bytes;   // a code or data file's data writes: exefs.data must hold them all (mods_exefs_data)
    if ((!strcmp(kind_s, "code") || !strcmp(kind_s, "data")) && sscanf(note, "data %lu", &bytes) == 1)
        m->data_bytes += (uint32_t)bytes;
    return 1;
}

// atmosphere/exefs_patches/<name>/ of a mod: each <name> folder's files.
static int exefs_patches_cb(const char *leaf, int kind, uint64_t size, void *ctx) {
    (void)size;
    ExefsWalk *w = ctx;
    if (kind != PLAT_FS_DIR) return 1;
    char folder[4300], rel[600];
    snprintf(folder, sizeof folder, "%s/%s", w->folder, leaf);
    snprintf(rel, sizeof rel, "atmosphere/exefs_patches/%s", leaf);
    ExefsWalk sub = {w->m, folder, rel, 0};
    plat_fs_list(folder, exefs_file_cb, &sub);
    w->unsupported |= sub.unsupported;
    return 1;
}

// The ExeFS patch files of mod m (folder path): 1 when one cannot be applied.
static int exefs_check(ModInfo *m, const char *path) {
    ExefsWalk w = {m, m->exefs, m->exefs + strlen(path) + 1, 0};
    if (m->exefs[0]) plat_fs_list(m->exefs, exefs_file_cb, &w);
    char patches[2200];
    snprintf(patches, sizeof patches, "%s/atmosphere/exefs_patches", path);
    ExefsWalk at = {m, patches, "", 0};
    if (plat_dir_exists(patches)) plat_fs_list(patches, exefs_patches_cb, &at);
    return w.unsupported || at.unsupported;
}

// 1 when the mod at path holds TKMM's split export, or a join of it that was stopped (installer/romfslite.py PARTS_NAMES,
// JOINING). TKMM writes a big merge such as ZGW as RomfsLiteEX/TKMM001, TKMM002, ... for the Switch plugins that read it.
static int split_export(const char *path) {
    static const char *const names[] = {"RomfsLiteEX", "RomfsliteEX", "romfs.joining"};
    char at[2048];
    for (size_t i = 0; i < sizeof names / sizeof *names; i++) {
        find_root(path, names[i], at, sizeof at);
        if (at[0]) return 1;
    }
    return 0;
}

// One mod folder, .tkcl archive or packed archive of the scan. A .zip, .7z or .rar dropped into mods is not read
// (the port has no unpacker); it gets a row of its own (MOD_PACKED, nothing in it used) so the Mods tab can say to
// unpack it, where it would otherwise be left out without a word.
static int scan_cb(const char *name, int kind, uint64_t size, void *ctx) {
    const char *disabled = ctx;
    int is_tkcl = (kind == PLAT_FS_FILE && ends_with_ci(name, ".tkcl"));
    int is_packed = (kind == PLAT_FS_FILE &&
                     (ends_with_ci(name, ".zip") || ends_with_ci(name, ".7z") || ends_with_ci(name, ".rar")));
    if (kind != PLAT_FS_DIR && !is_tkcl && !is_packed) return 1;
    if (texpacks_staging(name)) return 1;
    if (nmods == MAX_MODS) {
        rt_log("mods: more than %d entries in %s; the rest are left out", MAX_MODS, dir);
        return 0;
    }
    ModInfo *m = &mods[nmods];
    memset(m, 0, sizeof *m);
    m->id = nmods;
    char path[2100];
    if (snprintf(m->name, sizeof m->name, "%s", name) >= (int)sizeof m->name ||
        snprintf(path, sizeof path, "%s/%s", dir, name) >= (int)sizeof path) {
        rt_log("mods: %s: name too long, left out", name);
        return 1;
    }
    m->no_code = listed(cfg_get("TOTK_MODS_NO_CODE"), m->name);
    m->without_code = m->no_code || cfg_bool("TOTK_MODS_WITHOUT_CODE");
    m->enabled = !listed(disabled, m->name);
    if (is_tkcl) {
        m->kind = MOD_ARCHIVE;
        m->archive_size = size;
        m->problem = strchr(m->name, '|') ? MOD_BAD_NAME : MOD_MERGE_LATER;
        nmods++;
        return 1;
    }
    if (is_packed) {   // kind 0, no roots: romfs.c, cheats.c and the ExeFS code use only MOD_OK mods
        m->problem = MOD_PACKED;
        nmods++;
        return 1;
    }
    find_root(path, "romfs", m->romfs, sizeof m->romfs);
    if (!m->romfs[0]) find_root(path, "RomFS", m->romfs, sizeof m->romfs);   // HDPacks' spelling, where case counts
    if (!m->romfs[0]) find_root(path, "romfslite", m->romfs, sizeof m->romfs);
    if (split_export(path)) {
        // Kept off as a whole, a romfs folder beside the parts included: it is an older export or half of the mod.
        m->romfs[0] = 0;
        m->kind = MOD_ROMFS;
        m->problem = strchr(m->name, '|') ? MOD_BAD_NAME : MOD_PARTS_LATER;
        nmods++;
        return 1;
    }
    find_root(path, "exefs", m->exefs, sizeof m->exefs);
    find_root(path, "cheats", m->cheats, sizeof m->cheats);
    if (m->romfs[0] && has_file(m->romfs)) m->kind |= MOD_ROMFS;
    if (m->exefs[0]) plat_fs_list(m->exefs, exefs_cb, m);
    if (m->cheats[0]) plat_fs_list(m->cheats, cheats_cb, &m->kind);
    int unsupported = exefs_check(m, path);
    // A mod whose code part the port cannot use is off as a whole: its RomFS files may expect that code. Used without
    // its code (its switch, or mods_without_code = 1 for every mod), the code modules (m->code) and the ExeFS patch
    // files the port cannot apply are left out and the rest of the mod is used, when it has a rest. Each plugin of a
    // mod is built or refused on its own (tools/exefs_plugins.py), so a built plugin is such a rest too.
    int usable = m->nsets || m->ndata || m->kind & (MOD_ROMFS | MOD_CHEATS);
    int code_off = m->code[0] && (!m->without_code || !(m->kind & (MOD_ROMFS | MOD_EXEFS | MOD_CHEATS) || m->nplugins));
    m->problem = strchr(m->name, '|')                             ? MOD_BAD_NAME
               : code_off                                         ? MOD_PLUGIN
               : unsupported && (!m->without_code || !usable)     ? MOD_EXEFS_UNSUPPORTED
               : m->pending                                       ? MOD_EXEFS_LATER
               : usable                                           ? MOD_OK
               : m->kind & MOD_EXEFS                              ? MOD_EXEFS_OTHER
                                                                  : MOD_EMPTY;
    nmods++;
    return 1;
}

// The mods folder into out: TOTK_MODS_DIR, else <dir of totk.exe>/mods. 0 when the exe's path is unknown.
static int mods_folder(char *out, size_t cap) {
    const char *d = cfg_get("TOTK_MODS_DIR");
    if (d && *d) return snprintf(out, cap, "%s", d) < (int)cap;
    char exe[2048];
    if (!plat_exe_path(exe, sizeof exe)) return 0;
    char *cut = strrchr(exe, '/'), *back = strrchr(exe, '\\');
    if (back > cut) cut = back;
    if (!cut) return 0;
    *cut = 0;
    return snprintf(out, cap, "%s/mods", exe) < (int)cap;
}

typedef struct {
    const char *folder, *disabled;
    void (*cb)(const char *name, const char *romfs, void *ctx);
    void *ctx;
} Peek;

static int peek_cb(const char *name, int kind, uint64_t size, void *ctx) {
    (void)size;
    const Peek *pk = ctx;
    if (kind != PLAT_FS_DIR || texpacks_staging(name) || listed(pk->disabled, name)) return 1;
    char path[2100], romfs[2048];
    if (snprintf(path, sizeof path, "%s/%s", pk->folder, name) >= (int)sizeof path) return 1;
    find_root(path, "romfs", romfs, sizeof romfs);
    if (!romfs[0]) find_root(path, "RomFS", romfs, sizeof romfs);
    if (!romfs[0]) find_root(path, "romfslite", romfs, sizeof romfs);
    if (romfs[0]) pk->cb(name, romfs, pk->ctx);
    return 1;
}

// The folder holding totk.exe (no trailing slash), into out. 0 when unknown.
static int exe_folder(char *out, size_t cap) {
    if (!plat_exe_path(out, cap)) return 0;
    char *cut = strrchr(out, '/'), *back = strrchr(out, '\\');
    if (back > cut) cut = back;
    if (!cut) return 0;
    *cut = 0;
    return 1;
}

// Format 3 separates the installer's detailed cache key from the load order and settings the game can verify.
static char *read_merge_stamp(const char *base, char key[9]) {
    char p[2100];
    if (snprintf(p, sizeof p, "%s/build-cache/mods-merged/merge.stamp", base) >= (int)sizeof p) return NULL;
    uint64_t n = 0;
    char *txt = (char *)plat_file_read(p, &n);
    if (!txt) return NULL;
    int format3 = 0, has_key = 0;
    for (const char *line = txt; *line;) {
        const char *end = strchr(line, '\n');
        size_t len = end ? (size_t)(end - line) : strlen(line);
        if (len == 8 && !memcmp(line, "format=3", 8)) format3 = 1;
        if (len == 20 && !memcmp(line, "runtime_key=", 12)) {
            memcpy(key, line + 12, 8);
            key[8] = 0;
            has_key = 1;
        }
        line = end ? end + 1 : line + len;
    }
    if (format3 && has_key) return txt;
    free(txt);
    return NULL;
}

// The prepared folder of archive name from the stamp's prepared=<name>\t<id> lines: <base>/build-cache/mods-prepared/
// <id>/romfs into out. 1 when the stamp names it and the folder exists.
static int stamp_prepared_romfs(const char *stamp, const char *base, const char *name, char *out, size_t cap) {
    size_t nlen = strlen(name);
    for (const char *line = stamp; *line;) {
        const char *end = strchr(line, '\n');
        size_t len = end ? (size_t)(end - line) : strlen(line);
        if (len > 9 + nlen + 1 && !memcmp(line, "prepared=", 9) && !memcmp(line + 9, name, nlen) && line[9 + nlen] == '\t') {
            const char *id = line + 9 + nlen + 1;
            int idlen = (int)(len - (size_t)(id - line));
            int ok = idlen == 16 && strspn(id, "0123456789abcdef") == 16 &&
                     snprintf(out, cap, "%s/build-cache/mods-prepared/%.*s/romfs", base, idlen, id) < (int)cap;
            return ok && plat_dir_exists(out);
        }
        line = end ? end + 1 : line + len;
    }
    return 0;
}

#include "mod_options.inc"

static uint32_t merge_hash_string(uint32_t h, const char *s) {
    if (s)
        while (*s) h = (h ^ (uint8_t)*s++) * 0x01000193u;
    return h * 0x01000193u;
}

// ---- Loose folder mods that change the same mergeable files (installer/merge.py folder_conflicts).
// Two mods that both ship a pack, a map unit or a data table each ship the whole file: served as files, the higher
// mod's copy hides every change of the lower one (DotK and ZGW as two folders lose DotK's Depths objects that way). The
// setup's merge combines such files as a TKMM merge does, but only once something asks for it; this finds them at
// start, so a new conflict asks for the merge as a new archive does.

// installer/merge.py MERGEABLE_EXTS
static const char *const merge_exts[] = {
    ".pack.zs", ".sarc.zs", ".blarc.zs", ".bfarc.zs", ".byml.zs", ".bgyml.zs", ".msbt.zs", ".bfevfl.zs",
    ".pack", ".sarc", ".blarc", ".bfarc", ".byml", ".bgyml", ".msbt", ".bfevfl",
    ".bslnk.zs", ".belnk.zs", ".bslnk", ".belnk",
};

// installer/merge.py is_mergeable_path: a file the setup's merge combines, except the resource size table (romfs.c
// merges the tables at every start) and textures.
static int mergeable_path(const char *rel) {
    if (!strncasecmp(rel, "textogo/", 8) || !strncmp(rel, "System/Resource/ResourceSizeTable.", 34)) return 0;
    for (size_t k = 0; k < sizeof merge_exts / sizeof *merge_exts; k++)
        if (ends_with_ci(rel, merge_exts[k])) return 1;
    return 0;
}

typedef struct { uint64_t hash; int mod; } MergePath;   // a mergeable RomFS path and the mods index that ships it
typedef struct {
    MergePath *v;
    size_t n, cap;
    int mod, failed;
    char dir[4200], rel[2048];
    char text[16];   // "Mals/<locale>": the message archive the game reads, which every mod's message archive counts as
} MergeScan;

// The locale of the message archive the game reads (Mals/<locale>.Product.<n>.sarc.zs) for TOTK_LANG, as
// installer/merge.py game_locale and LANG_TO_MALS have it: unset or unknown is USen, and Portuguese on a build before
// 1.4.3 reads EUen (ov_system.c ov_language), which the imported Portuguese text replaces when it is there.
static const char *game_mals_locale(void) {
    static const char *const map[][2] = {
        {"en-US", "USen"}, {"en-GB", "EUen"}, {"ja", "JPja"}, {"fr", "EUfr"}, {"fr-CA", "USfr"}, {"de", "EUde"},
        {"it", "EUit"}, {"es", "EUes"}, {"es-419", "USes"}, {"pt-BR", "USpt"}, {"pt", "USpt"}, {"nl", "EUnl"},
        {"ru", "EUru"}, {"ko", "KRko"}, {"zh-Hans", "CNzh"}, {"zh-CN", "CNzh"}, {"zh-Hant", "TWzh"}, {"zh-TW", "TWzh"},
    };
    const char *lang = cfg_get("TOTK_LANG");
    if (!lang || !*lang) return "USen";
    if (!RT_V143 && (!strcmp(lang, "pt-BR") || !strcmp(lang, "pt"))) return "EUen";
    for (size_t i = 0; i < sizeof map / sizeof *map; i++)
        if (!strcmp(lang, map[i][0])) return map[i][1];
    return "USen";
}

const char *mods_mals_locale(void) { return game_mals_locale(); }

// 1 when rel names a message archive (Mals/<locale>.Product.<n>.sarc.zs, installer/merge.py mals_locale); its locale's
// four letters at rel + 5.
static int is_mals_path(const char *rel) {
    return !strncmp(rel, "Mals/", 5) && !strchr(rel + 5, '/') && strstr(rel + 5, ".Product.") == rel + 9;
}

typedef struct { const char *locale; int any, own; } MalsSeen;

static int mals_seen_cb(const char *name, int kind, uint64_t size, void *ctx) {
    (void)size;
    MalsSeen *m = ctx;
    char rel[300];
    if (kind == PLAT_FS_FILE && snprintf(rel, sizeof rel, "Mals/%s", name) < (int)sizeof rel && is_mals_path(rel)) {
        m->any = 1;
        m->own |= !strncmp(rel + 5, m->locale, 4);
    }
    return 1;
}

// installer/merge.py folder_needs_text_base: a folder mod that ships message archives, none of them for the game's
// language. Served as it is the game never reads its messages (the ZGW converter's mods\ZGW has Mals/USen alone, so a
// Spanish game showed none of ZGW's menus), so the setup merges them onto the game's archive for the language.
static int folder_needs_text_base(const char *romfs, const char *locale) {
    char mals[2100];
    if (snprintf(mals, sizeof mals, "%s/Mals", romfs) >= (int)sizeof mals || !plat_dir_exists(mals)) return 0;
    MalsSeen m = {locale, 0, 0};
    plat_fs_list(mals, mals_seen_cb, &m);
    return m.any && !m.own;
}

static void merge_scan_add(MergeScan *s, const char *rel) {
    if (!mergeable_path(rel)) return;
    // installer/merge.py text_layer_path: every message archive a mod ships, whatever its locale, is merged into the one
    // the game reads
    if (is_mals_path(rel)) rel = s->text;
    if (s->n == s->cap) {
        size_t cap = s->cap ? 2 * s->cap : 4096;
        MergePath *v = realloc(s->v, cap * sizeof *v);
        if (!v) {
            s->failed = 1;
            return;
        }
        s->v = v, s->cap = cap;
    }
    uint64_t h = 0xcbf29ce484222325ull;   // FNV-1a 64 of the exact path, as installer/merge.py compares them
    for (const char *p = rel; *p; p++) h = (h ^ (uint8_t)*p) * 0x100000001b3ull;
    s->v[s->n++] = (MergePath){h, s->mod};
}

static int merge_scan_cb(const char *name, int kind, uint64_t size, void *ctx) {
    (void)size;
    MergeScan *s = ctx;
    size_t dl = strlen(s->dir), rl = strlen(s->rel);
    // installer/merge.py scan_folder_mergeable leaves out the top TexToGo folder: texture packs hold thousands of files
    if (kind == PLAT_FS_DIR && !rl && !strcasecmp(name, "TexToGo")) return 1;
    if (snprintf(s->dir + dl, sizeof s->dir - dl, "/%s", name) < (int)(sizeof s->dir - dl) &&
        snprintf(s->rel + rl, sizeof s->rel - rl, "%s%s", rl ? "/" : "", name) < (int)(sizeof s->rel - rl)) {
        if (kind == PLAT_FS_DIR) plat_fs_list(s->dir, merge_scan_cb, s);
        else if (kind == PLAT_FS_FILE) merge_scan_add(s, s->rel);
    }
    s->dir[dl] = 0;
    s->rel[rl] = 0;
    return 1;
}

static int merge_path_order(const void *a, const void *b) {
    const MergePath *x = a, *y = b;
    if (x->hash != y->hash) return (x->hash > y->hash) - (x->hash < y->hash);
    return (x->mod > y->mod) - (x->mod < y->mod);
}

// The enabled folder mods that share a mergeable file with another enabled mod (a folder, or an archive whose prepared
// index.tsv the stamp names) into in[] (1 each), and the number of such files; 0 when there is none, as for
// installer/merge.py folder_conflicts. Archives count only where a folder takes part, since the setup merges the
// files two archives share already. The game's text is a writer of the message archive the game reads, under the mods,
// when a folder mod's messages miss the game's language (folder_needs_text_base) or the imported Portuguese text is
// served (ov_pt_br_pack_active): the folder mod shares that archive with it, so the setup puts the mod's messages on the
// game's text for the language.
static int folder_merge_conflicts(const char *stamp, const char *base, char *in) {
    int folders = 0, archives = 0, text_base = ov_pt_br_pack_active();
    const char *locale = game_mals_locale();
    for (int i = 0; i < nmods; i++) {
        const ModInfo *m = &mods[i];
        if (!m->enabled || m->problem == MOD_BAD_NAME) continue;
        if (m->kind & MOD_ARCHIVE) archives++;
        else if (m->romfs[0]) folders++, text_base = text_base || folder_needs_text_base(m->romfs, locale);
    }
    if (!folders || (folders < 2 && !(stamp && archives) && !text_base)) return 0;
    MergeScan *s = calloc(1, sizeof *s);
    if (!s) return 0;
    snprintf(s->text, sizeof s->text, "Mals/%s", locale);
    // archive[nmods]: the game's text, counted as a writer that is not a folder (merge_scan_add files any message
    // archive name under s->text)
    char *archive = calloc(nmods + 1, 1);
    if (archive && text_base) {
        archive[nmods] = 1;
        s->mod = nmods;
        merge_scan_add(s, "Mals/base.Product.0.sarc.zs");
    }
    for (int i = 0; archive && i < nmods; i++) {
        const ModInfo *m = &mods[i];
        if (!m->enabled || m->problem == MOD_BAD_NAME) continue;
        s->mod = i;
        if (!(m->kind & MOD_ARCHIVE)) {
            if (!m->romfs[0]) continue;
            snprintf(s->dir, sizeof s->dir, "%s", m->romfs);
            s->rel[0] = 0;
            plat_fs_list(s->dir, merge_scan_cb, s);
            continue;
        }
        // build-cache/mods-prepared/<id>/index.tsv: path<TAB>size<TAB>hash per file the archive writes
        char romfs[2048], idx[2100];
        uint64_t len = 0;
        char *txt = NULL;
        if (stamp && stamp_prepared_romfs(stamp, base, m->name, romfs, sizeof romfs) &&
            snprintf(idx, sizeof idx, "%.*sindex.tsv", (int)(strlen(romfs) - 5), romfs) < (int)sizeof idx)
            txt = (char *)plat_file_read(idx, &len);
        archive[i] = 1;
        for (char *line = txt; line && *line;) {
            char *end = strchr(line, '\n'), *tab = strchr(line, '\t');
            if (end) *end = 0;
            if (tab) {
                *tab = 0;
                merge_scan_add(s, line);
            }
            line = end ? end + 1 : NULL;
        }
        free(txt);
    }
    int shared = 0;
    if (archive && !s->failed) {
        qsort(s->v, s->n, sizeof *s->v, merge_path_order);
        for (size_t a = 0, b; a < s->n; a = b) {
            int mods_in = 0, folder = 0;
            for (b = a; b < s->n && s->v[b].hash == s->v[a].hash; b++) {
                mods_in += b == a || s->v[b].mod != s->v[b - 1].mod;
                folder |= !archive[s->v[b].mod];
            }
            if (mods_in < 2 || !folder) continue;
            shared++;
            for (size_t k = a; k < b; k++)
                if (!archive[s->v[k].mod]) in[s->v[k].mod] = 1;
        }
    }
    free(archive);
    free(s->v);
    free(s);
    return shared;
}

// installer/merge.py runtime_key: the language, the archive options and the enabled archives (name, size) in the
// load order, with the folder mods in their places (name, "folder") when the merge takes folders in.
static uint32_t merge_runtime_key(int folders, int has_base, const char *base) {
    uint32_t h = merge_hash_string(0x811C9DC5u, cfg_get("TOTK_LANG"));
    h = merge_hash_string(h, cfg_get("TOTK_MODS_OPTIONS"));
    for (int i = 0; i < nmods; i++) {
        ModInfo *m = &mods[i];
        if (!m->enabled || m->problem == MOD_BAD_NAME) continue;
        if (m->kind & MOD_ARCHIVE) {
            char sizebuf[32];
            snprintf(sizebuf, sizeof sizebuf, "%llu", (unsigned long long)m->archive_size);
            h = merge_hash_string(merge_hash_string(h, m->name), sizebuf);
        } else if (folders && m->romfs[0]) {
            h = merge_hash_string(merge_hash_string(h, m->name), "folder");
        }
    }
    // Mix the imported 1.4.3 PT-BR base Mals size into the key when present on a pre-1.4.3 install (matching
    // installer/merge.py mods_key): adding or removing romfs-pt-br invalidates merge.stamp so .tkcl mods re-merge onto
    // the new base automatically. Unchanged when absent.
    if (has_base && !RT_V143) {
        char ptpath[2100];
        if (snprintf(ptpath, sizeof ptpath, "%s/romfs-pt-br/Mals/EUen.Product.121.sarc.zs", base) < (int)sizeof ptpath) {
            int64_t ptsz = plat_file_size(ptpath);
            if (ptsz >= 0) {
                char ptbuf[48];
                int pn = snprintf(ptbuf, sizeof ptbuf, "%lld", (long long)ptsz);
                for (const char *p = "ptbr"; *p; p++) h = (h ^ (uint8_t)*p) * 0x01000193u;
                h = (h ^ 0u) * 0x01000193u;
                for (int j = 0; j < pn; j++) h = (h ^ (uint8_t)ptbuf[j]) * 0x01000193u;
                h = (h ^ 0u) * 0x01000193u;
            }
        }
    }
    return h;
}

// Match installer/merge.py runtime_key. Only a merge with folder conflicts depends on the position of loose mods.
static void resolve_merged_archives(void) {
    merged_romfs_path[0] = 0;
    merged_owner_idx = -1;
    merged_pending_count = 0;
    merged_pending_key = 0;
    if (!strcmp(cfg_value("TOTK_MODS_MERGE"), "off")) return;

    char base[2048], want[9], got[9], mromfs[2048];
    int has_base = exe_folder(base, sizeof base);
    char *stamp = has_base ? read_merge_stamp(base, got) : NULL;
    int folders = stamp && strstr(stamp, "\nfolder=");
    int enabled_archives = 0;
    for (int i = 0; i < nmods; i++)
        enabled_archives += mods[i].enabled && mods[i].problem != MOD_BAD_NAME && (mods[i].kind & MOD_ARCHIVE);
    // A merge without folders while folder mods share files: the setup merges them (installer/steps.py MergeMods).
    // Once it has, the stamp lists the folders and the key above holds their names, so a folder added or moved later
    // asks for the merge again.
    int new_folders = 0;
    char *in = !folders && has_base && nmods ? calloc(nmods, 1) : NULL;
    int shared = in ? folder_merge_conflicts(stamp, base, in) : 0;
    if (shared) {
        char names[512] = "";
        for (int i = 0; i < nmods; i++) {
            if (!in[i]) continue;
            new_folders++;
            size_t k = strlen(names);
            snprintf(names + k, sizeof names - k, "%s%s", k ? ", " : "", mods[i].name);
        }
        rt_log("mods: %s: %d pack, data or message files that another enabled mod or the game's text in %s changes "
               "too; the setup merges them at this start, as a TKMM merge would (served apart, the higher mod's whole "
               "file hides the other's changes, and messages in another language than the game's are never read)",
               names, shared, game_mals_locale());
    }
    free(in);
    if (stamp) {
        for (int i = 0; i < nmods; i++) {
            ModInfo *m = &mods[i];
            if (!(m->kind & MOD_ARCHIVE) || m->enabled || m->problem == MOD_BAD_NAME) continue;
            if (stamp_prepared_romfs(stamp, base, m->name, m->romfs, sizeof m->romfs)) load_options(m);
            m->romfs[0] = 0;
        }
    }
    if (!enabled_archives && !folders && !new_folders) {
        free(stamp);
        return;
    }
    uint32_t h = merge_runtime_key(folders, has_base, base);
    if (new_folders) {
        // the key the merge's stamp will hold; the rebuild that merges them is asked for by mods_merge_pending
        merged_pending_count = new_folders;
        merged_pending_key = merge_runtime_key(1, has_base, base);
        if (!enabled_archives) {
            free(stamp);
            return;
        }
    }
    snprintf(want, sizeof want, "%08X", h);
    int valid = stamp && !strcmp(want, got) &&
                snprintf(mromfs, sizeof mromfs, "%s/build-cache/mods-merged/romfs", base) < (int)sizeof mromfs &&
                plat_dir_exists(mromfs);
    // every enabled archive needs its prepared folder; one that is gone waits for the merge with the others
    for (int i = 0; valid && i < nmods; i++) {
        ModInfo *m = &mods[i];
        if (!(m->kind & MOD_ARCHIVE) || !m->enabled || m->problem == MOD_BAD_NAME) continue;
        valid = stamp_prepared_romfs(stamp, base, m->name, m->romfs, sizeof m->romfs);
    }
    if (valid && folders) {
        const char *owner = strstr(stamp, "\nowner=");
        if (owner) {
            owner += 7;
            size_t len = strcspn(owner, "\n");
            for (int i = 0; i < nmods; i++) {
                if (mods[i].enabled && strlen(mods[i].name) == len && !memcmp(owner, mods[i].name, len)) {
                    merged_owner_idx = i;
                    break;
                }
            }
        }
        valid = merged_owner_idx >= 0;
    }
    free(stamp);
    if (!valid) {
        for (int i = 0; i < nmods; i++)
            if (mods[i].kind & MOD_ARCHIVE) mods[i].romfs[0] = 0;
        merged_pending_count = enabled_archives + folders + new_folders;
        if (!new_folders) merged_pending_key = h;
        return;
    }

    snprintf(merged_romfs_path, sizeof merged_romfs_path, "%s", mromfs);
    for (int i = 0; i < nmods; i++) {
        ModInfo *m = &mods[i];
        if (!(m->kind & MOD_ARCHIVE) || !m->enabled || m->problem == MOD_BAD_NAME) continue;
        load_options(m);
        m->kind |= MOD_ROMFS;
        char ext_mod[2048], ext_exefs[2048], ext_cheats[2048];
        int has_ext = snprintf(ext_mod, sizeof ext_mod, "%s/build-cache/mods-merged/extracted/%s", base, m->name) <
                          (int)sizeof ext_mod && plat_dir_exists(ext_mod);
        if (has_ext) {
            if (snprintf(ext_exefs, sizeof ext_exefs, "%s/exefs", ext_mod) < (int)sizeof ext_exefs &&
                plat_dir_exists(ext_exefs))
                snprintf(m->exefs, sizeof m->exefs, "%s", ext_exefs);
            if (snprintf(ext_cheats, sizeof ext_cheats, "%s/cheats", ext_mod) < (int)sizeof ext_cheats &&
                plat_dir_exists(ext_cheats))
                snprintf(m->cheats, sizeof m->cheats, "%s", ext_cheats);
        }
        if (m->exefs[0]) plat_fs_list(m->exefs, exefs_cb, m);
        if (m->cheats[0]) plat_fs_list(m->cheats, cheats_cb, &m->kind);
        int unsupported = has_ext ? exefs_check(m, ext_mod) : 0;
        int usable = m->nsets || m->ndata || (m->kind & (MOD_ROMFS | MOD_CHEATS));
        int code_off = m->code[0] && (!m->without_code || !(m->kind & (MOD_ROMFS | MOD_EXEFS | MOD_CHEATS) || m->nplugins));
        m->problem = code_off                                         ? MOD_PLUGIN
                   : unsupported && (!m->without_code || !usable)     ? MOD_EXEFS_UNSUPPORTED
                   : m->pending                                       ? MOD_EXEFS_LATER
                   : MOD_OK;
        if (m->problem == MOD_OK && merged_owner_idx < 0) merged_owner_idx = i;
    }
}

void mods_peek_romfs(void (*cb)(const char *name, const char *romfs, void *ctx), void *ctx) {
    char folder[2048];
    if (mods_folder(folder, sizeof folder) && plat_dir_exists(folder)) {
        Peek pk = {folder, cfg_get("TOTK_MODS_DISABLED"), cb, ctx};
        plat_fs_list(folder, peek_cb, &pk);
    }
    char base[2048], mromfs[2048], got[9];
    char *stamp = strcmp(cfg_value("TOTK_MODS_MERGE"), "off") && exe_folder(base, sizeof base)
                      ? read_merge_stamp(base, got) : NULL;
    if (!stamp) return;
    // the archives' prepared folders (prepared=<name>\t<id>), then the shared files merged from them
    for (const char *line = stamp; *line;) {
        const char *end = strchr(line, '\n');
        size_t len = end ? (size_t)(end - line) : strlen(line);
        const char *tab = len > 9 && !memcmp(line, "prepared=", 9) ? memchr(line, '\t', len) : NULL;
        char name[256];
        if (tab && tab - line - 9 < (int)sizeof name) {
            snprintf(name, sizeof name, "%.*s", (int)(tab - line - 9), line + 9);
            if (!listed(cfg_get("TOTK_MODS_DISABLED"), name) &&
                stamp_prepared_romfs(stamp, base, name, mromfs, sizeof mromfs))
                cb(name, mromfs, ctx);
        }
        line = end ? end + 1 : line + len;
    }
    free(stamp);
    if (snprintf(mromfs, sizeof mromfs, "%s/build-cache/mods-merged/romfs", base) < (int)sizeof mromfs &&
        plat_dir_exists(mromfs))
        cb("mods-merged", mromfs, ctx);
}

// ---- mod patches (the comment at the top)

// 1 when the source line "<path>\t<size>\t<sha256>" names a file of romfs with that size and SHA-256.
static int patch_source_same(const char *romfs, const char *line, size_t len) {
    char rel[1024], hex[65];
    unsigned long long size;
    const char *t1 = memchr(line, '\t', len);
    if (!t1 || (size_t)(t1 - line) >= sizeof rel) return 0;
    snprintf(rel, sizeof rel, "%.*s", (int)(t1 - line), line);
    if (sscanf(t1 + 1, "%llu\t%64[0-9a-f]", &size, hex) != 2 || strlen(hex) != 64 || strstr(rel, "..")) return 0;
    char path[3200];
    if (snprintf(path, sizeof path, "%s/%s", romfs, rel) >= (int)sizeof path) return 0;
    PlatFile *f = plat_file_open(path);
    if (!f) return 0;
    PlatFileId id;
    if (!plat_file_id(f, &id) || id.size != size) {
        plat_file_close(f);
        return 0;
    }
    uint8_t *data = size ? malloc((size_t)size) : NULL;
    if (size && !data) {
        plat_file_close(f);
        return 0;
    }
    uint64_t off = 0;
    int ok = 1;
    while (off < size) {
        uint32_t chunk = size - off > (16u << 20) ? (16u << 20) : (uint32_t)(size - off);
        int64_t got = plat_file_pread(f, data + off, chunk, off);
        if (got <= 0) {
            ok = 0;
            break;
        }
        off += (uint64_t)got;
    }
    plat_file_close(f);
    int same = 0;
    if (ok) {
        uint8_t d[32];
        char got[65];
        sha256(data, (size_t)size, d);
        for (int i = 0; i < 32; i++) snprintf(got + 2 * i, 3, "%02x", d[i]);
        same = !strcmp(got, hex);
    }
    free(data);
    return same;
}

typedef struct { const char *line; size_t len; } PatchSrc;
typedef struct {
    const char *romfs;
    const PatchSrc *srcs;
    int count;
    int next;
    int bad;   // lowest failing index, or count while all match
} PatchSrcWork;

static void patch_source_worker(void *arg) {
    PatchSrcWork *w = arg;
    for (;;) {
        int i = __atomic_fetch_add(&w->next, 1, __ATOMIC_RELAXED);
        if (i >= w->count || i >= __atomic_load_n(&w->bad, __ATOMIC_RELAXED)) break;
        if (!patch_source_same(w->romfs, w->srcs[i].line, w->srcs[i].len)) {
            int cur = __atomic_load_n(&w->bad, __ATOMIC_RELAXED);
            while (i < cur && !__atomic_compare_exchange_n(&w->bad, &cur, i, 1, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {}
            break;
        }
    }
}

// Whether the switches in totk.ini have the patch folder name on.
static int patch_wanted(const char *name, int default_off) {
    return default_off ? listed(cfg_get("TOTK_MOD_PATCHES_ON"), name) : !listed(cfg_get("TOTK_MOD_PATCHES_OFF"), name);
}

// 1 when the patch.txt text has the whole line `want`.
static int patch_line(const char *txt, const char *want) {
    size_t n = strlen(want);
    for (const char *line = txt; *line;) {
        size_t len = strcspn(line, "\r\n");
        if (len == n && !memcmp(line, want, n)) return 1;
        line += len;
        line += strspn(line, "\r\n");
    }
    return 0;
}

int mods_patch_maps_used(const char *path) {
    char file[2400];
    if (snprintf(file, sizeof file, "%s/patch.txt", path) >= (int)sizeof file) return 1;
    uint64_t n = 0;
    char *txt = (char *)plat_file_read(file, &n);
    if (!txt) return 1;
    const char *name = strrchr(path, '/');
    int used = !patch_line(txt, "default=off") || patch_wanted(name ? name + 1 : path, 1);
    free(txt);
    return used;
}

typedef struct { const char *base; } PatchScan;

// One folder of mod-patches/: its patch.txt and romfs/, given to the mod it targets.
static int patch_scan_cb(const char *name, int kind, uint64_t size, void *ctx) {
    (void)size;
    const PatchScan *ps = ctx;
    if (kind != PLAT_FS_DIR || strlen(name) >= sizeof ((ModPatch *)0)->id) return 1;
    char path[2400], romfs[2400];
    if (snprintf(path, sizeof path, "%s/%s/patch.txt", ps->base, name) >= (int)sizeof path ||
        snprintf(romfs, sizeof romfs, "%s/%s/romfs", ps->base, name) >= (int)sizeof romfs || !plat_dir_exists(romfs))
        return 1;
    uint64_t n = 0;
    char *txt = (char *)plat_file_read(path, &n);
    if (!txt) return 1;
    ModInfo *m = NULL;
    for (const char *line = txt; *line && !m;) {   // target= first, then the rest of the file
        const char *end = strchr(line, '\n');
        size_t len = end ? (size_t)(end - line) : strlen(line);
        if (len && line[len - 1] == '\r') len--;
        if (len > 7 && !memcmp(line, "target=", 7))
            for (int i = 0; i < nmods; i++)
                if (strlen(mods[i].name) == len - 7 && !memcmp(mods[i].name, line + 7, len - 7)) m = &mods[i];
        line = end ? end + 1 : line + strlen(line);
    }
    if (!m || m->patch_count >= MOD_PATCHES_MAX || !m->romfs[0]) {
        if (!m) rt_log("mods: patch %s: its mod is not in the mods folder; not used", name);
        else if (m->romfs[0]) rt_log("mods: patch %s: %s has %d patches already; not used", name, m->name, m->patch_count);
        free(txt);
        return 1;
    }
    ModPatch *grown = realloc(m->patches, (size_t)(m->patch_count + 1) * sizeof *grown);
    if (!grown) {
        free(txt);
        return 1;
    }
    m->patches = grown;
    ModPatch *p = &m->patches[m->patch_count++];
    memset(p, 0, sizeof *p);
    int sources = 0, cap = 0, same = 1;
    PatchSrc *srcs = NULL;
    for (const char *line = txt; *line;) {
        const char *end = strchr(line, '\n');
        size_t len = end ? (size_t)(end - line) : strlen(line);
        if (len && line[len - 1] == '\r') len--;
        if (len > 6 && !memcmp(line, "label=", 6)) snprintf(p->label, sizeof p->label, "%.*s", (int)(len - 6), line + 6);
        if (len > 5 && !memcmp(line, "desc=", 5)) snprintf(p->desc, sizeof p->desc, "%.*s", (int)(len - 5), line + 5);
        if (len > 6 && !memcmp(line, "order=", 6)) p->order = atoi(line + 6);
        if (len == 12 && !memcmp(line, "when=cel_off", 12)) p->cel_off = 1;
        if (len == 11 && !memcmp(line, "default=off", 11)) p->default_off = 1;
        if (len > 7 && !memcmp(line, "source=", 7)) {
            if (sources == cap) {
                int ncap = cap ? cap * 2 : 64;
                PatchSrc *ns = realloc(srcs, (size_t)ncap * sizeof *srcs);
                if (ns) srcs = ns, cap = ncap;
            }
            if (sources < cap) srcs[sources++] = (PatchSrc){line + 7, len - 7};
            else same = 0;
        }
        line = end ? end + 1 : line + strlen(line);
    }
    if (same && sources > 0) {
        PatchSrcWork w = {m->romfs, srcs, sources, 0, sources};
        int cpus = (int)plat_cpu_usable();
        int nthreads = cpus > 8 ? 8 : cpus;
        if (nthreads > sources) nthreads = sources;
        PlatThread *th[8] = {0};
        int spawned = 0;
        for (int t = 1; t < nthreads; t++)
            if ((th[spawned] = plat_thread_new(patch_source_worker, &w, "patch check"))) spawned++;
        patch_source_worker(&w);
        for (int t = 0; t < spawned; t++) plat_thread_join(th[t]);
        if (w.bad < sources) {
            same = 0;
            rt_log("mods: patch %s: %.*s of %s is not the file it was made from", name,
                   (int)strcspn(srcs[w.bad].line, "\t"), srcs[w.bad].line, m->name);
        }
    }
    free(srcs);
    free(txt);
    snprintf(p->romfs, sizeof p->romfs, "%s", romfs);
    snprintf(p->id, sizeof p->id, "%s", name);
    if (!p->label[0]) snprintf(p->label, sizeof p->label, "%s", name);
    p->want = patch_wanted(name, p->default_off);
    p->state = !sources || !same ? MOD_PATCH_STALE : p->want ? MOD_PATCH_ON : MOD_PATCH_OFF;
    p->start_state = p->state;
    p->idle = p->cel_off && cfg_bool("TOTK_CEL_SHADING");
    if (p->idle && p->state == MOD_PATCH_ON)
        rt_log("mods: patch %s: made for cel shading off, which is on at start; not used this run", name);
    rt_log("mods: patch %s for %s: %s (%d source files)", name, m->name,
           p->state == MOD_PATCH_ON ? "on" : p->state == MOD_PATCH_STALE ? "made from other files; not used"
           : p->default_off ? "off (its default)" : "switched off", sources);
    return 1;
}

// The patches of one mod, the lowest first: by patch.txt's order=, then by folder name, so the folder listing's order
// (which differs between file systems) never decides which patch wins a file.
static int patch_order(const void *a, const void *b) {
    const ModPatch *x = a, *y = b;
    return x->order != y->order ? (x->order > y->order) - (x->order < y->order) : strcmp(x->id, y->id);
}

// The port's own code patches, given to the mods that can use them.
static _Atomic unsigned code_live;   // bit ModPatch.code: its mod runs since the start
static _Atomic unsigned code_on;     // bit ModPatch.code: switched on

int mods_code_patch_on(int code) { return (atomic_load(&code_live) & atomic_load(&code_on)) >> code & 1; }

static const struct { int code; const char *id, *set; } code_patches[] = {   // set: the code sites it needs, NULL none
    {MOD_PATCH_POSE_WHEEL, "zgw-pose-wheel", "zgw_wheel"},
    {MOD_PATCH_POSE_PLAY, "zgw-pose-play", "anim_player"},
    {MOD_PATCH_FACE_PLAY, "zgw-face-play", "anim_player"},
    {MOD_PATCH_IDLE_POSES, "zgw-idle-poses", "anim_player"},
    {MOD_PATCH_AUTO_GEAR, "zgw-auto-gear", NULL},
    {MOD_PATCH_AUTO_HOOD, "zgw-auto-hood", "armor_sets"},
};

static char zgw_poses[2200];
const char *mods_zgw_poses(void) { return zgw_poses[0] ? zgw_poses : NULL; }

static void code_patch_add(ModInfo *m, int code, const char *id) {
    if (m->patch_count >= MOD_PATCHES_MAX) return;
    ModPatch *grown = realloc(m->patches, (size_t)(m->patch_count + 1) * sizeof *grown);
    if (!grown) return;
    m->patches = grown;
    ModPatch *p = &m->patches[m->patch_count++];
    memset(p, 0, sizeof *p);
    snprintf(p->id, sizeof p->id, "%s", id);
    snprintf(p->label, sizeof p->label, "%s", id);   // the menu has its own text for it
    p->code = code;
    p->default_off = 1;
    p->want = patch_wanted(p->id, 1);
    p->state = p->start_state = p->want ? MOD_PATCH_ON : MOD_PATCH_OFF;
    if (m->enabled && m->problem == MOD_OK) atomic_fetch_or(&code_live, 1u << p->code);
    if (p->want) atomic_fetch_or(&code_on, 1u << p->code);
    rt_log("mods: patch %s for %s: %s (built in)", p->id, m->name, p->want ? "on" : "off (its default)");
}

static void code_patches_scan(void) {
    for (int i = 0; i < nmods; i++) {
        ModInfo *m = &mods[i];
        char path[2200];
        // ZGW, under whatever name: a merged folder or archive has its pose menu's list and its plugin too
        if (!m->romfs[0] || !(m->kind & MOD_SUBSDK) || m->without_code ||
            snprintf(path, sizeof path, "%s/PoseWheel/zgw-pose-wheel.json", m->romfs) >= (int)sizeof path ||
            !plat_file_exists(path))
            continue;
        if (!zgw_poses[0] && m->enabled && m->problem == MOD_OK) snprintf(zgw_poses, sizeof zgw_poses, "%s", path);
        for (size_t k = 0; k < sizeof code_patches / sizeof *code_patches; k++)
            if (!code_patches[k].set || rt_patch_set(code_patches[k].set) >= 0)   // built for this game version
                code_patch_add(m, code_patches[k].code, code_patches[k].id);
    }
}

static void mod_patches_scan(void) {
    code_patches_scan();
    char base[2100];
    if (!exe_folder(base, sizeof base) || strlen(base) + 13 >= sizeof base) return;
    strcat(base, "/mod-patches");
    if (!plat_dir_exists(base)) return;
    PatchScan ps = {base};
    plat_fs_list(base, patch_scan_cb, &ps);
    for (int i = 0; i < nmods; i++)
        if (mods[i].patch_count > 1) qsort(mods[i].patches, (size_t)mods[i].patch_count, sizeof(ModPatch), patch_order);
}

// ---- texture heap room for mod patches (mods_patch_tex_kib)
// ZgwSkin's patch enlarges ZGW's textures for Zelda: her face colour from 512 to 2048, her eyes from 128 to 512, her
// skin's normal, occlusion and specular maps to the colour's size, and a full mip chain on every map. These textures
// stream into the game's TextureHeap. ZGW alone nearly fills that heap at its shipped size, so with the patch on and no
// texture pack growing it the game ran out of texture memory: armour in the inventory never finished loading and the
// panic Blood Moon came back again and again (issue #318). So the texture heap grows by what the patch's textures
// unpack to beyond the files they replace, every variant counted. mem_init sizes the pool before mods_scan runs
// (resolution.c tex_heap_extra_kib), so this reads the patches the way mods_peek_romfs reads the mods: without the
// source check, which only costs a stale patch some unused room.

// The bytes a .txtg file's surfaces unpack to (one zstd frame each, txtg.py has the layout); 0 when the file is
// missing or not a TexToGo texture. Reads only the header, surface size table and 18-byte zstd frame headers instead
// of loading the whole texture into memory.
static uint64_t txtg_unpacked(const char *path) {
    PlatFile *f = plat_file_open(path);
    if (!f) return 0;
    PlatFileId id;
    uint8_t hdr[0x50];
    if (!plat_file_id(f, &id) || id.size < sizeof hdr ||
        plat_file_pread(f, hdr, sizeof hdr, 0) != (int64_t)sizeof hdr || memcmp(hdr + 4, "6PK0", 4)) {
        plat_file_close(f);
        return 0;
    }
    uint32_t layers = (uint32_t)(hdr[12] | hdr[13] << 8), mips = hdr[14], count = layers * mips;
    uint64_t at = 0x50 + 12ull * count;
    if (!count || at > id.size) {
        plat_file_close(f);
        return 0;
    }
    uint8_t small[8 * 64];
    size_t tbytes = (size_t)count * 8;
    uint8_t *pairs = count <= 64 ? small : malloc(tbytes);
    if (!pairs || plat_file_pread(f, pairs, (uint32_t)tbytes, 0x50 + 4ull * count) != (int64_t)tbytes) {
        if (pairs != small) free(pairs);
        plat_file_close(f);
        return 0;
    }
    uint64_t sum = 0;
    for (uint32_t i = 0; i < count && at <= id.size; i++) {
        const uint8_t *pair = pairs + 8ull * i;
        uint32_t size = (uint32_t)(pair[0] | pair[1] << 8 | pair[2] << 16 | (uint32_t)pair[3] << 24);
        if (size > id.size - at) break;
        uint8_t fh[18];   // ZSTD_FRAMEHEADERSIZE_MAX
        uint32_t want = size < sizeof fh ? size : (uint32_t)sizeof fh;
        if (plat_file_pread(f, fh, want, at) != (int64_t)want) break;
        unsigned long long raw = ZSTD_getFrameContentSize(fh, want);
        if (raw != ZSTD_CONTENTSIZE_UNKNOWN && raw != ZSTD_CONTENTSIZE_ERROR) sum += raw;
        at += size;
    }
    if (pairs != small) free(pairs);
    plat_file_close(f);
    return sum;
}

typedef struct { const char *target; char romfs[2048]; } PatchTarget;

static void patch_target_cb(const char *name, const char *romfs, void *ctx) {
    PatchTarget *pt = ctx;
    if (!pt->romfs[0] && !strcmp(name, pt->target)) snprintf(pt->romfs, sizeof pt->romfs, "%s", romfs);
}

typedef struct { const char *patch_tex, *target_tex; uint64_t grow; } PatchTex;

static int patch_tex_cb(const char *name, int kind, uint64_t size, void *ctx) {
    (void)size;
    PatchTex *pt = ctx;
    size_t n = strlen(name);
    if (kind != PLAT_FS_FILE || n < 6 || strcasecmp(name + n - 5, ".txtg")) return 1;
    char a[2600], b[2600];
    if (snprintf(a, sizeof a, "%s/%s", pt->patch_tex, name) >= (int)sizeof a ||
        snprintf(b, sizeof b, "%s/%s", pt->target_tex, name) >= (int)sizeof b)
        return 1;
    uint64_t now = txtg_unpacked(a), was = txtg_unpacked(b);
    if (now > was) pt->grow += now - was;
    return 1;
}

static struct { const char *base; uint64_t kib; } PT;

// One folder of mod-patches/: its growth added to PT.kib when this start will use it (patch_scan_cb's rules but the
// source check: its target switched on, the patch not switched off, cel shading off for a when=cel_off patch).
static int patch_tex_dir_cb(const char *name, int kind, uint64_t size, void *ctx) {
    (void)size, (void)ctx;
    if (kind != PLAT_FS_DIR) return 1;
    char path[2400];
    if (snprintf(path, sizeof path, "%s/%s/patch.txt", PT.base, name) >= (int)sizeof path) return 1;
    uint64_t n = 0;
    char *txt = (char *)plat_file_read(path, &n);
    if (!txt) return 1;
    char target[256] = "";
    int cel_off = 0;
    for (const char *line = txt; *line;) {
        const char *end = strchr(line, '\n');
        size_t len = end ? (size_t)(end - line) : strlen(line);
        if (len && line[len - 1] == '\r') len--;
        if (len > 7 && len - 7 < sizeof target && !memcmp(line, "target=", 7))
            snprintf(target, sizeof target, "%.*s", (int)(len - 7), line + 7);
        if (len == 12 && !memcmp(line, "when=cel_off", 12)) cel_off = 1;
        line = end ? end + 1 : line + strlen(line);
    }
    int wanted = patch_wanted(name, patch_line(txt, "default=off"));
    free(txt);
    if (!wanted || !target[0] || (cel_off && cfg_bool("TOTK_CEL_SHADING"))) return 1;
    PatchTarget tg = {target, ""};
    mods_peek_romfs(patch_target_cb, &tg);   // only switched-on mods
    if (!tg.romfs[0]) return 1;
    char patch_tex[2400], target_tex[2100];
    if (snprintf(patch_tex, sizeof patch_tex, "%s/%s/romfs/TexToGo", PT.base, name) >= (int)sizeof patch_tex ||
        snprintf(target_tex, sizeof target_tex, "%s/TexToGo", tg.romfs) >= (int)sizeof target_tex ||
        !plat_dir_exists(patch_tex))
        return 1;
    PatchTex pt = {patch_tex, target_tex, 0};
    plat_fs_list(patch_tex, patch_tex_cb, &pt);
    uint64_t kib = (pt.grow + 1023) >> 10;
    if (kib) {
        PT.kib += kib;
        rt_log("mods: patch %s: its textures unpack to %llu KiB more than %s's; the texture heap grows by that",
               name, (unsigned long long)kib, target);
    }
    return 1;
}

uint64_t mods_patch_tex_kib(void) {
    static int done;
    if (done) return PT.kib;
    done = 1;
    char base[2100];
    if (!exe_folder(base, sizeof base) || strlen(base) + 13 >= sizeof base) return 0;
    strcat(base, "/mod-patches");
    if (!plat_dir_exists(base)) return 0;
    PT.base = base;
    plat_fs_list(base, patch_tex_dir_cb, NULL);
    PT.base = NULL;
    PT.kib = (PT.kib + 1023) & ~1023ull;   // whole MiB, as the setting is
    if (PT.kib && !rt_knob("PATCH_TEX_ROOM", "1")) {   // test switch: 0 leaves the room out (the #318 baseline)
        rt_log("mods: TOTK_PATCH_TEX_ROOM=0: the texture heap does not grow for the mod patches");
        PT.kib = 0;
    }
    return PT.kib;
}

static int scanned;
static volatile int32_t start_known;   // mods_scan has filled start_order and start_enabled

void mods_scan(void) {
    if (scanned) return;
    scanned = 1;
    if (!mods_folder(dir, sizeof dir)) return;
    if (!plat_dir_exists(dir)) {
        rt_log("mods: no folder %s", dir);
        return;
    }
    mods = calloc(MAX_MODS, sizeof *mods);
    if (!mods) return;
    plat_fs_list(dir, scan_cb, (void *)cfg_get("TOTK_MODS_DISABLED"));
    order_list = cfg_get("TOTK_MODS_ORDER");
    qsort(mods, nmods, sizeof *mods, by_order);
    order_list = NULL;
    initial_options = cfg_get("TOTK_MODS_OPTIONS");
    if (!initial_options) initial_options = "";
    resolve_merged_archives();
    mod_patches_scan();
    for (int i = 0; i < nmods; i++) {
        if (mods[i].romfs[0])
            mods[i].texture_grow_kib = texpacks_inspect(mods[i].romfs, &mods[i].hdpack_4k),
            mods[i].textures_only = mods[i].kind == MOD_ROMFS && texpacks_only(mods[i].romfs);
        snprintf(start_order[i], sizeof start_order[i], "%s", mods[i].name);
        start_enabled[i] = mods[i].enabled;
        start_no_code[i] = mods[i].no_code;
        const ModInfo *m = &mods[i];
        rt_log("mods: %s: %s,%s%s%s%s%s, %s%s%s", m->name, m->enabled ? "on" : "off", m->kind & MOD_ROMFS ? " romfs" : "",
               m->kind & MOD_EXEFS ? " exefs" : "", m->kind & MOD_SUBSDK ? " subsdk" : "",
               m->kind & MOD_CHEATS ? " cheats" : "", m->kind ? "" : " no files", problem_name(m->problem),
               m->note[0] ? ": " : "", m->note);
        if (m->code[0] && m->problem != MOD_PLUGIN)
            rt_log("mods: %s: used without its code: its code module (%s) does not load; the rest of the mod is used",
                   m->name, m->code);
        if (m->unsupported && m->problem != MOD_EXEFS_UNSUPPORTED)
            rt_log("mods: %s: used without its code: %u ExeFS patch files the port cannot apply are left out (%s); the "
                   "rest of the mod is used", m->name, m->unsupported, m->note);
    }
    rt_log("mods: %d folders in %s", nmods, dir);
    plat_xchg32(&start_known, 1);   // start_order/start_enabled are final: mods_zgw_on may read them from any thread
}

// Whether a mod's name is ZGW's: "ZGW", alone or with something after it ("ZGW-1.0.8.tkcl", "ZGW 1.0.8").
int mods_zgw_name(const char *name) {
    return !strncasecmp(name, "ZGW", 3) && !isalnum((unsigned char)name[3]);
}

int mods_zgw_on(void) {
    // The start's list, not the menu's edits since: those take effect at the next start. The mods named ZGW decide, one
    // switched on being enough (an unpacked ZGW may lie switched off beside its archive); a build without one (ZGW
    // merged into one archive) goes by the ZGW heap policy compiled into its plugins.
    if (plat_add32(&start_known, 0)) {
        int named = 0;
        for (int i = 0; i < nmods; i++) {
            if (!mods_zgw_name(start_order[i])) continue;
            if (start_enabled[i]) return 1;
            named = 1;
        }
        if (named) return 0;
    }
    return plugins_has_zgw_heap();
}

// ---- ExeFS data writes (build-cache/exefs.data; tools/exefs_patches.py data_line has the format)

// 1 when key names one of m's usable ExeFS patch files: one with a patch set, or one with data writes only.
static int owns(const ModInfo *m, uint32_t key) {
    for (int k = 0; k < m->nsets; k++)
        if (m->sets[k] == key) return 1;
    for (int k = 0; k < m->ndata; k++)
        if (m->data[k] == key) return 1;
    return 0;
}

static int hex_digit(char c) {
    return c >= '0' && c <= '9'   ? c - '0'
         : c >= 'a' && c <= 'f'   ? c - 'a' + 10
         : c >= 'A' && c <= 'F'   ? c - 'A' + 10
                                  : -1;
}

// One line: "<file hash>\t<content hash>\t<offset in main>\t<bytes>[\tbase|\ttext]", all hex. 0 when malformed. text:
// a patch file's words in main's zero gaps between functions, below code_end (tools/exefs_patches.py far_convert).
typedef struct { char key[9], content[9]; uint64_t off; uint8_t bytes[256]; int n, base, text; } DataRun;
static int parse_run(const char *line, size_t len, DataRun *r) {
    char copy[1100], *f[6];
    if (len >= sizeof copy) return 0;
    memcpy(copy, line, len);
    copy[len] = 0;
    int nf = 0;
    for (char *p = copy; p && nf < 6; nf++) {
        f[nf] = p;
        p = strchr(p, '\t');
        if (p) *p++ = 0;
    }
    if (nf < 4 || nf > 5 || strlen(f[0]) != 8 || strlen(f[1]) != 8) return 0;
    memcpy(r->key, f[0], 9);
    memcpy(r->content, f[1], 9);
    char *end;
    r->off = strtoull(f[2], &end, 16);
    size_t hex = strlen(f[3]);
    if (!*f[2] || *end || !hex || hex % 2 || hex / 2 > sizeof r->bytes) return 0;
    r->n = (int)(hex / 2);
    for (int i = 0; i < r->n; i++) {
        int hi = hex_digit(f[3][2 * i]), lo = hex_digit(f[3][2 * i + 1]);
        if (hi < 0 || lo < 0) return 0;
        r->bytes[i] = (uint8_t)(hi << 4 | lo);
    }
    r->base = nf == 5 && !strcmp(f[4], "base");
    r->text = nf == 5 && !strcmp(f[4], "text");
    return nf == 4 || (r->base && r->n == 8) || r->text;
}

// During startup the loader has finished mapping main and guest threads have not started. A protection
// query covers a whole region. Reuse it for adjacent patch runs within one pass, checking both bounds
// because patch files need not be sorted. A custom store may change mappings, so query each page there.
typedef struct {
    uint64_t first, end, limit;
    int prot;
} MainRegion;

static int main_protection(MainRegion *region, uint64_t page) {
    uint64_t end;
    if (!region) return plat_mem_state(page, page + 0x1000, &end);
    if (page < region->first || page >= region->end) {
        region->first = page;
        region->prot = plat_mem_state(page, region->limit, &region->end);
    }
    return region->prot;
}

// Stores n bytes into the loaded main at a: a read-only page (.rodata, loader.c seal) is writable for its part of the
// copy only, as cheats.c wr_main does. 0 when a page is neither readable nor writable.
static int store_main(MainRegion *region, uint64_t a, const uint8_t *from, int n) {
    while (n > 0) {
        uint64_t page = a & ~0xFFFull;
        int k = (int)(page + 0x1000 - a);
        if (k > n) k = n;
        int prot = main_protection(region, page);
        if (prot != PLAT_PROT_READ && prot != PLAT_PROT_RW) return 0;
        if (prot == PLAT_PROT_READ && !plat_mem_protect(page, 0x1000, PLAT_PROT_RW)) return 0;
        memcpy((void *)(uintptr_t)a, from, (size_t)k);
        if (prot == PLAT_PROT_READ && !plat_mem_protect(page, 0x1000, PLAT_PROT_READ)) return 0;
        a += (uint64_t)k;
        from += k;
        n -= k;
    }
    return 1;
}

// 1 when the n bytes at a (in the loaded main, or the probe's buffer standing in for it) are readable and all zero.
static int zeros_main(MainRegion *region, uint64_t a, int n) {
    for (uint64_t p = a & ~0xFFFull; p < a + (uint64_t)n; p += 0x1000) {
        int prot = main_protection(region, p);
        if (prot != PLAT_PROT_READ && prot != PLAT_PROT_RW) return 0;
    }
    for (int i = 0; i < n; i++)
        if (((const uint8_t *)(uintptr_t)a)[i]) return 0;
    return 1;
}

long mods_exefs_data(const ModInfo *m, uint64_t base, uint64_t size, uint64_t code_end,
                     int (*store)(uint64_t addr, const uint8_t *bytes, int n)) {
    long total = 0, found = 0;
    for (int pass = 0; pass < 2; pass++) {   // pass 0 checks every line, pass 1 stores
        MainRegion region = {.limit = base + size};
        MainRegion *pages = store ? NULL : &region;
        // exefs.data must hold every byte the status lines count: one missing or cut short would leave the code
        // patches on without their data
        if (pass && found != (long)m->data_bytes) {
            rt_log("mods: %s: build-cache/exefs.data holds %ld of the %u bytes its ExeFS patch files write", m->name,
                   found, m->data_bytes);
            return -1;
        }
        for (const char *line = exefs_data(), *next; *line; line = next) {
            const char *nl = strchr(line, '\n');
            size_t len = nl ? (size_t)(nl - line) : strlen(line);
            next = nl ? nl + 1 : line + len;
            if (len && line[len - 1] == '\r') len--;
            char key[9];
            snprintf(key, sizeof key, "%.*s", (int)(len < 8 ? len : 8), line);
            if (!len || *line == '#' || !owns(m, (uint32_t)strtoul(key, NULL, 16))) continue;
            DataRun r;
            char kind[16], over[256], note[256];
            // a line whose file the status does not list as built (another content) or that leaves main's data: the
            // two build-cache files and this build disagree
            // a text line may lie below code_end, in main's code and its padding, but only over zeros: the gaps between
            // functions, where no lifted code reads; anything else there is the game's own instructions
            if (!parse_run(line, len, &r) || !status_line(r.key, r.content, kind, over, note) ||
                (strcmp(kind, "code") && strcmp(kind, "data")) || (!r.text && r.off < code_end) || r.off > size ||
                (uint64_t)r.n > size - r.off || (r.text && !zeros_main(pages, base + r.off, r.n))) {
                rt_log("mods: %s: a line of build-cache/exefs.data does not fit this build: %.*s", m->name, (int)len,
                       line);
                return -1;
            }
            if (!pass) {
                found += r.n;
                continue;
            }
            if (r.base) {   // a DT_RELR word holds its addend; the dynamic linker adds the module's base
                uint64_t w;
                memcpy(&w, r.bytes, 8);
                w += base;
                memcpy(r.bytes, &w, 8);
            }
            int ok = store ? store(base + r.off, r.bytes, r.n) : store_main(pages, base + r.off, r.bytes, r.n);
            if (!ok) {
                rt_log("mods: %s: cannot write main+%#llx", m->name, (unsigned long long)r.off);
                return -1;
            }
            total += r.n;
        }
    }
    return total;
}

static char *dup_text(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s) + 1;
    char *d = malloc(n);
    if (d) memcpy(d, s, n);
    return d;
}

void mods_probe_cache(const char *status, const char *data) {
    free(status_text);
    free(data_text);
    status_text = dup_text(status);
    data_text = dup_text(data);
}

void mods_probe_plugins(const char *status, const char *stale) {
    free(plugin_status_text);
    free(plugin_stale_text);
    plugin_status_text = dup_text(status);
    plugin_stale_text = dup_text(stale);
    no_stale_file = status != NULL;
}

void mods_rescan(void) {
    for (int i = 0; i < nmods; i++) free(mods[i].patches);
    free(mods);
    mods = NULL;
    nmods = 0;
    nconflicts = 0;
    merged_romfs_path[0] = 0;
    merged_owner_idx = -1;
    merged_pending_count = 0;
    merged_pending_key = 0;
    atomic_store(&code_live, 0);
    atomic_store(&code_on, 0);
    scanned = 0;
}

// ---- the conflict table

void mods_conflict(int winner, int loser, ModPart part, uint32_t count) {
    for (int i = 0; i < nconflicts; i++) {
        ModConflict *c = &conflicts[i];
        if (c->winner == winner && c->loser == loser && c->part == part) {
            c->count += count;
            return;
        }
    }
    if (nconflicts == MAX_CONFLICTS) return;   // a mod list with more pairs than that: the rest goes unshown
    conflicts[nconflicts++] = (ModConflict){winner, loser, part, count};
}

int mods_conflict_count(void) { return nconflicts; }
const ModConflict *mods_conflict_at(int i) { return i >= 0 && i < nconflicts ? &conflicts[i] : NULL; }

const ModInfo *mods_by_id(int id) {
    for (int i = 0; i < nmods; i++)
        if (mods[i].id == id) return &mods[i];
    return NULL;
}

void mods_conflicts_log(ModPart part) {
    static const char *const unit[MOD_PARTS] = {"files", "bytes of main's data", "code sites"};
    for (int i = 0; i < nconflicts; i++) {
        const ModConflict *c = &conflicts[i];
        const ModInfo *w = mods_by_id(c->winner), *l = mods_by_id(c->loser);
        if (c->part != part || !w || !l) continue;
        rt_log("mods: %s: overrides %s at %u %s", w->name, l->name, c->count, unit[part]);
        rt_log("mods: %s: %u %s overridden by %s", l->name, c->count, unit[part], w->name);
    }
}

// Switches the patch set mod_<key> on and gives it rank; -1 when this build lacks it (logged).
static int set_on(const ModInfo *m, uint32_t key, int rank) {
    char name[32];
    snprintf(name, sizeof name, "mod_%08x", key);
    int set = rt_patch_set(name);
    if (set >= 0) {
        rt_patch_rank(set, rank);
        rt_patch_switch(set, 1);
    } else {
        rt_log("mods: %s: patch set %s is not in this build", m->name, name);
    }
    return set;
}

// The mod in use whose ExeFS patch file has the patch set, NULL for a set of no mod.
static const ModInfo *set_owner(int set) {
    const char *name = rt_patch_name(set);
    if (!name || strncmp(name, "mod_", 4)) return NULL;
    uint32_t key = (uint32_t)strtoul(name + 4, NULL, 16);
    for (int i = 0; i < nmods; i++)
        for (int k = 0; start_enabled[i] && mods[i].problem == MOD_OK && k < mods[i].nsets; k++)
            if (mods[i].sets[k] == key) return &mods[i];
    return NULL;
}

// The contested code sites (patches.c): which mod's code runs at each, logged, and one site per losing mod in the
// conflict table. Two files of one mod on one site are no conflict: the later file in the mod runs (the tie rule of
// rt_patch_picks, as emulators apply a mod's files in name order, each over the one before).
static void code_conflicts(void) {
    int logged = 0, contested = 0;
    for (int i = 0; i < rt_patch_pick_count(); i++) {
        const RtPatchPick *p = rt_patch_pick_at(i);
        int w = rt_patch_pick_winner(i);
        const ModInfo *wm = w >= 0 ? set_owner(p->sets[w]) : NULL;
        if (!wm) continue;
        char lost[512] = "";
        const ModInfo *seen[16];
        int nseen = 0;
        for (int j = 0; j < p->nsets; j++) {
            const ModInfo *lm = j != w && rt_patch_enabled(p->sets[j]) ? set_owner(p->sets[j]) : NULL;
            int dup = !lm || lm == wm;
            for (int k = 0; !dup && k < nseen; k++) dup = seen[k] == lm;
            if (dup) continue;
            if (nseen < 16) seen[nseen++] = lm;
            mods_conflict(wm->id, lm->id, MOD_PART_CODE, 1);
            size_t at = strlen(lost);
            snprintf(lost + at, sizeof lost - at, "%s%s", at ? ", " : "", lm->name);
        }
        if (!*lost) continue;
        contested++;
        if (logged++ < 32)
            rt_log("mods: code site %s+%#x: %s's patch runs; %s's stays off (higher in the list wins)", p->module,
                   p->offset, wm->name, lost);
    }
    if (logged > 32) rt_log("mods: %d more contested code sites", logged - 32);
    if (contested) mods_conflicts_log(MOD_PART_CODE);
}

// The data bytes stored at start, by mod: the overlaps are data conflicts.
typedef struct { uint64_t addr; int n, id, pos; } DataSpan;
static DataSpan *spans;
static int nspans, cap_spans, span_id, span_pos;
static int (*span_store)(uint64_t addr, const uint8_t *bytes, int n);

static int record_store(uint64_t addr, const uint8_t *bytes, int n) {
    if (!(span_store ? span_store(addr, bytes, n) : store_main(NULL, addr, bytes, n))) return 0;
    if (nspans == cap_spans) {
        int cap = cap_spans ? 2 * cap_spans : 256;
        DataSpan *grown = realloc(spans, (size_t)cap * sizeof *spans);
        if (!grown) return 1;   // stored; only its conflict goes unseen
        spans = grown, cap_spans = cap;
    }
    spans[nspans++] = (DataSpan){addr, n, span_id, span_pos};
    return 1;
}

static int by_addr(const void *a, const void *b) {
    uint64_t x = ((const DataSpan *)a)->addr, y = ((const DataSpan *)b)->addr;
    return (x > y) - (x < y);
}

// Bytes two mods both wrote: the higher one's stayed (mods_exefs_apply stores bottom first).
static void data_conflicts(void) {
    qsort(spans, (size_t)nspans, sizeof *spans, by_addr);
    int any = 0;
    for (int i = 0; i < nspans; i++) {
        uint64_t end = spans[i].addr + (uint64_t)spans[i].n;
        for (int j = i + 1; j < nspans && spans[j].addr < end; j++) {
            if (spans[j].id == spans[i].id) continue;
            uint64_t jend = spans[j].addr + (uint64_t)spans[j].n;
            uint32_t n = (uint32_t)((jend < end ? jend : end) - spans[j].addr);
            const DataSpan *hi = spans[i].pos < spans[j].pos ? &spans[i] : &spans[j];
            mods_conflict(hi->id, hi == &spans[i] ? spans[j].id : spans[i].id, MOD_PART_DATA, n);
            any = 1;
        }
    }
    free(spans);
    spans = NULL;
    nspans = cap_spans = 0;
    if (any) mods_conflicts_log(MOD_PART_DATA);
}

// ---- The built-in Descend (recomp/descend; tools/exefs_patches.py descend_lines): the patch set `descend`, which the
// QOL tab switches (runtime/ui/menu.cpp qol_apply), and data lines under the file hash DESCEND_KEY: Ultimate Ascend's
// words in main's zero gaps, its new code and the constants that code reads. They are stored whether the setting is on
// or not: only the set's own code reads those gaps, so the game runs as before with the set off, and switching it on in
// play needs nothing more (the mod starts itself at its first hook, its input poll). The set stays off for good when
// the data cannot all be stored, or while an enabled mod patches its sites (Ultimate Ascend installed as a mod: its own
// copy runs).
#define DESCEND_KEY "3FD9F805"   // FNV-1a 32 of "descend"
static int descend_state;        // 0 not built, 1 usable, 2 data not stored, 3 replaced by a mod
static char descend_by[sizeof mods[0].name];   // state 3: the enabled mod that replaces it, for the QOL row

static void descend_apply(uint64_t base, uint64_t size, uint64_t code_end,
                          int (*store)(uint64_t addr, const uint8_t *bytes, int n)) {
    descend_state = 0;
    descend_by[0] = 0;
    int set = rt_patch_set("descend");
    if (set < 0) return;
    // An enabled mod that patches its sites (Ultimate Ascend installed as a mod) runs its own copy: its text lines go
    // over the same zero gaps, which must still be zeros for them (mods_exefs_data), so the built-in stores nothing.
    for (int i = 0; i < nmods; i++) {
        const ModInfo *m = &mods[i];
        if (!start_enabled[i] || m->problem != MOD_OK) continue;
        char over[256];
        snprintf(over, sizeof over, "%s", m->overrides);
        for (char *s = strtok(over, ","); s; s = strtok(NULL, ","))
            if (!strcmp(s, "descend")) {
                rt_patch_switch(set, 0);
                descend_state = 3;
                snprintf(descend_by, sizeof descend_by, "%s", m->name);
                rt_log("mods: %s replaces the built-in Descend; it stays off", m->name);
                return;
            }
    }
    // its status line gives the content hash and the bytes its data lines hold
    char content[9] = "", note[256] = "";
    for (const char *line = exefs_status(), *next; *line; line = next) {
        const char *nl = strchr(line, '\n');
        size_t len = nl ? (size_t)(nl - line) : strlen(line);
        next = nl ? nl + 1 : line + len;
        if (len > 18 && !memcmp(line, DESCEND_KEY "\t", 9)) {
            snprintf(content, sizeof content, "%.8s", line + 9);
            break;
        }
    }
    char kind[16], over[256];
    ModInfo d;
    memset(&d, 0, sizeof d);
    snprintf(d.name, sizeof d.name, "Descend (built in)");
    d.nsets = 1;
    d.sets[0] = (uint32_t)strtoul(DESCEND_KEY, NULL, 16);
    const char *bytes = content[0] && status_line(DESCEND_KEY, content, kind, over, note) &&
                                !strcmp(kind, "code") && !strncmp(note, "data ", 5)
                            ? note + 5 : NULL;
    d.data_bytes = bytes ? (uint32_t)strtoul(bytes, NULL, 10) : 0;
    long stored = bytes && size ? mods_exefs_data(&d, base, size, code_end, store) : -1;
    if (stored < 0) {
        rt_patch_switch(set, 0);
        descend_state = 2;
        rt_log("mods: the built-in Descend stays off: its data writes could not all be stored");
        return;
    }
    descend_state = 1;
    rt_log("mods: the built-in Descend: %ld bytes of main's data stored, %s", stored,
           rt_patch_enabled(set) ? "on" : "off (descend = 0)");
}

int mods_descend_usable(void) { return descend_state == 1; }

int mods_descend_state(const char **by) {
    if (by) *by = descend_by;
    return descend_state;
}

void mods_exefs_apply(uint64_t base, uint64_t size, uint64_t code_end,
                      int (*store)(uint64_t addr, const uint8_t *bytes, int n)) {
    // The built-in Descend first: its data is the bottom layer, below every mod's.
    descend_apply(base, size, code_end, store);
    // bottom first: the top mod's data writes land last and win, as its RomFS files do. Patch sets are switches
    // (rt_patch_switch); the mod's position ranks them, so where two mods patch one code site the higher one's runs
    // (rt_patch_picks after the loop).
    span_store = store;
    for (int i = nmods - 1; i >= 0; i--) {
        const ModInfo *m = &mods[i];
        if (!start_enabled[i] || m->problem != MOD_OK || !(m->nsets || m->ndata)) continue;
        // the data first: a mod whose data writes cannot all be stored keeps its code patches off too, as half of a
        // patch file is worse than none
        span_id = m->id, span_pos = i;
        long stored = size ? mods_exefs_data(m, base, size, code_end, record_store) : 0;
        if (stored < 0) {
            rt_log("mods: %s: its ExeFS patch files stay off: their data writes could not all be stored", m->name);
            continue;
        }
        for (int k = 0; k < m->nsets; k++) set_on(m, m->sets[k], i);
        char over[256];
        snprintf(over, sizeof over, "%s", m->overrides);
        for (char *s = strtok(over, ","); s; s = strtok(NULL, ",")) {
            int set = rt_patch_set(s);
            if (set >= 0) rt_patch_switch(set, 0);
            if (!strcmp(s, "descend") && descend_state == 1) {   // the QOL switch leaves it off too
                descend_state = 3;
                snprintf(descend_by, sizeof descend_by, "%s", m->name);
            }
            rt_log("mods: %s replaces the port's patch set %s; it stays off", m->name, s);
        }
        rt_log("mods: %s: %d ExeFS patch files on, %ld bytes of main's data stored", m->name, m->nsets + m->ndata,
               stored);
    }
    span_store = NULL;
    data_conflicts();
    rt_patch_picks();
    code_conflicts();
}

// build-cache/plugins.stale next to totk.exe: one more line (--probe-mods keeps it in memory).
static void stale_append(const char *line) {
    size_t had = plugin_stale_text ? strlen(plugin_stale_text) : 0, n = strlen(line);
    char *grown = realloc(plugin_stale_text, had + n + 1);
    if (grown) {
        if (!plugin_stale_text) grown[0] = 0;
        memcpy(grown + had, line, n + 1);
        plugin_stale_text = grown;
    }
    char path[2100];
    if (no_stale_file || !plat_exe_path(path, sizeof path)) return;
    char *cut = strrchr(path, '/'), *back = strrchr(path, '\\');
    if (back > cut) cut = back;
    if (!cut || snprintf(cut + 1, sizeof path - (size_t)(cut + 1 - path), "build-cache/plugins.stale") >=
                    (int)(sizeof path - (size_t)(cut + 1 - path)))
        return;
    FILE *f = fopen(path, "ab");
    if (!f) {
        rt_log("mods: cannot write %s", path);
        return;
    }
    fputs(line, f);
    fclose(f);
}

void mods_plugin_off(int set, const char *why) {
    const ModInfo *owner = set_owner(set);
    rt_patch_switch(set, 0);
    if (!owner) return;
    ModInfo *m = (ModInfo *)owner;
    snprintf(m->plugin_off, sizeof m->plugin_off, "%s", why);
    const char *name = rt_patch_name(set);
    uint32_t key = name ? (uint32_t)strtoul(name + 4, NULL, 16) : 0;
    for (int k = 0; k < m->nplugins; k++) {
        if (m->plugin_keys[k] != key) continue;
        char line[400];
        snprintf(line, sizeof line, "%08X\t%08X\t%s\n", key, m->plugin_contents[k], why);
        stale_append(line);
    }
    rt_log("mods: %s: its plugin stays off this run (%s); it waits for the rebuild at the next start", m->name, why);
    int kept = 0;   // the code conflicts counted anew without the set
    for (int i = 0; i < nconflicts; i++)
        if (conflicts[i].part != MOD_PART_CODE) conflicts[kept++] = conflicts[i];
    nconflicts = kept;
    code_conflicts();
}

void mods_exefs_switch(void) {
    mods_scan();
    const RtLoaded *main_mod = NULL;
    for (int i = 0; ldr_module(i); i++)
        if (!strcmp(ldr_module(i)->name, "main")) main_mod = ldr_module(i);
    if (main_mod) mods_exefs_apply(main_mod->base, main_mod->size, main_mod->text_end, NULL);
    else mods_exefs_apply(0, 0, 0, NULL);
}

int mods_exefs_pending(uint32_t *key) {
    int n = 0;
    for (int i = 0; i < nmods; i++) {
        if (!start_enabled[i] || mods[i].problem != MOD_EXEFS_LATER) continue;
        n += (int)mods[i].pending;
        *key = (*key ^ mods[i].pending_key) * 0x01000193u;
    }
    return n;
}

int mods_merge_pending(uint32_t *key) {
    int n = merged_pending_count;
    if (n) *key = (*key ^ merged_pending_key) * 0x01000193u;
    for (int i = 0; i < nmods; i++) {   // the setup removes rebuild.skip once joined, so the name is key enough
        if (!start_enabled[i] || mods[i].problem != MOD_PARTS_LATER) continue;
        *key = (*key ^ fnv(mods[i].name, strlen(mods[i].name))) * 0x01000193u;
        n++;
    }
    return n;
}

const char *mods_merged_romfs(void) { return merged_romfs_path; }
int mods_merged_owner_index(void) { return merged_owner_idx; }

const char *mods_dir(void) { return dir; }
int mods_count(void) { return nmods; }
ModInfo *mods_at(int i) { return i >= 0 && i < nmods ? &mods[i] : NULL; }

// TOTK_MODS_ORDER as every listed name top first; TOTK_MODS_DISABLED as the switched-off names; TOTK_MODS_NO_CODE as
// the names used without their code. A name holding '|' would split into two; it is left out of all (its mod is
// unusable anyway).
static void write_keys(void) {
    if (cfg_from_env("TOTK_MODS_DISABLED")) return;   // the companion's safe start: every mod off, for this run only
    size_t cap = (size_t)nmods * 257 + 1, pcap = 1;
    for (int i = 0; i < nmods; i++) pcap += (size_t)mods[i].patch_count * (sizeof mods[i].patches->id + 1);
    char *order = calloc(cap, 1), *off = calloc(cap, 1), *no_code = calloc(cap, 1);
    char *patches_off = calloc(pcap, 1), *patches_on = calloc(pcap, 1);
    if (order && off && no_code && patches_off && patches_on) {
        for (int i = 0; i < nmods; i++) {
            if (mods[i].problem == MOD_BAD_NAME) continue;
            if (*order) strcat(order, "|");
            strcat(order, mods[i].name);
            if (!mods[i].enabled) {
                if (*off) strcat(off, "|");
                strcat(off, mods[i].name);
            }
            if (mods[i].no_code) {
                if (*no_code) strcat(no_code, "|");
                strcat(no_code, mods[i].name);
            }
            for (int k = 0; k < mods[i].patch_count; k++) {   // each list names the patches that differ from their default
                const ModPatch *p = &mods[i].patches[k];
                if (p->want != p->default_off) continue;
                char *list = p->default_off ? patches_on : patches_off;
                if (*list) strcat(list, "|");
                strcat(list, p->id);
            }
        }
        cfg_set("TOTK_MODS_ORDER", order);
        cfg_set("TOTK_MODS_DISABLED", off);
        cfg_set("TOTK_MODS_NO_CODE", no_code);
        cfg_set("TOTK_MOD_PATCHES_OFF", patches_off);
        cfg_set("TOTK_MOD_PATCHES_ON", patches_on);
    }
    free(order);
    free(off);
    free(no_code);
    free(patches_off);
    free(patches_on);
}

void mods_set_enabled(int i, int on) {
    if (i < 0 || i >= nmods) return;
    mods[i].enabled = on != 0;
    write_keys();
}

void mods_set_no_code(int i, int on) {
    if (i < 0 || i >= nmods) return;
    mods[i].no_code = on != 0;
    write_keys();
}

void mods_set_patch(int i, int p, int on) {
    if (i < 0 || i >= nmods || p < 0 || p >= mods[i].patch_count || mods[i].patches[p].state == MOD_PATCH_STALE) return;
    mods[i].patches[p].want = on != 0;
    mods[i].patches[p].state = on ? MOD_PATCH_ON : MOD_PATCH_OFF;
    int code = mods[i].patches[p].code;
    if (code) {   // one switch for every mod that lists it: they share the id in totk.ini
        for (int m = 0; m < nmods; m++)
            for (int k = 0; k < mods[m].patch_count; k++)
                if (mods[m].patches[k].code == code)
                    mods[m].patches[k].want = on != 0, mods[m].patches[k].state = mods[i].patches[p].state;
        if (on) atomic_fetch_or(&code_on, 1u << code);
        else atomic_fetch_and(&code_on, ~(1u << code));
    }
    write_keys();
}

void mods_move(int i, int delta) {
    int j = i + delta;
    if (i < 0 || i >= nmods || j < 0 || j >= nmods || i == j) return;
    ModInfo t = mods[i];
    mods[i] = mods[j];
    mods[j] = t;
    write_keys();
}

int mods_cel_patch_waiting(void) {
    int cel_on = cfg_own_bool("TOTK_CEL_SHADING") != 0;   // not what an effects bypass shows for a moment
    for (int i = 0; i < nmods; i++)
        for (int k = 0; mods[i].enabled && k < mods[i].patch_count; k++) {
            const ModPatch *p = &mods[i].patches[k];
            if (p->cel_off && p->state == MOD_PATCH_ON && p->idle != cel_on) return 1;
        }
    return 0;
}

int mods_changed(void) {
    const char *options = cfg_get("TOTK_MODS_OPTIONS");
    if (initial_options && strcmp(initial_options, options ? options : "")) return 1;
    for (int i = 0; i < nmods; i++) {
        if (strcmp(mods[i].name, start_order[i]) || mods[i].enabled != start_enabled[i] ||
            mods[i].no_code != start_no_code[i])
            return 1;
        for (int k = 0; k < mods[i].patch_count; k++)
            if (!mods[i].patches[k].code && mods[i].patches[k].state != mods[i].patches[k].start_state) return 1;
    }
    return 0;
}
