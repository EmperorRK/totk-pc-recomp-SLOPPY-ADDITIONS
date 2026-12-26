// Mods whose files are merged. The setup joins the .tkcl archives, and loose mods that change the same packs, data tables
// or messages, into build-cache/mods-merged (installer/merge.py) and leaves a stamp there. Here the stamp is held against
// the list of this start: does it fit, the archives come from what the setup prepared, else they wait for the next merge.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "cfg.h"
#include "fnv.h"
#include "host.h"
#include "mods_list.h"
#include "ov.h"
#include "platform/platform.h"

static char merged_romfs_path[2048];
static int merged_owner_idx = -1;
static int merged_pending_count;
static uint32_t merged_pending_key;

void mods_merge_reset(void) {
    merged_romfs_path[0] = 0;
    merged_owner_idx = -1;
    merged_pending_count = 0;
    merged_pending_key = 0;
}

const char *mods_merged_romfs(void) { return merged_romfs_path; }
int mods_merged_owner_index(void) { return merged_owner_idx; }

// The folder of totk.exe, without a separator behind it
static int exe_folder(char *out, size_t cap) {
    if (!mods_beside_exe(out, cap, "")) return 0;
    out[strlen(out) - 1] = 0;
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

// installer/merge.py is_mergeable_path: a file the setup's merge combines, except the resource size table (rom_sizes.c
// merges the tables at every start) and textures.
static int mergeable_path(const char *rel) {
    if (!strncasecmp(rel, "textogo/", 8) || !strncmp(rel, "System/Resource/ResourceSizeTable.", 34)) return 0;
    for (size_t k = 0; k < sizeof merge_exts / sizeof *merge_exts; k++)
        if (mods_ends(rel, merge_exts[k])) return 1;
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
// 1.4.3 reads EUen (sys_text.c ov_language), which the imported Portuguese text replaces when it is there.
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
    for (int i = 0; i < mod_list.n; i++) {
        const ModInfo *m = &mod_list.at[i];
        if (!m->enabled || m->problem == MOD_BAD_NAME) continue;
        if (m->kind & MOD_ARCHIVE) archives++;
        else if (m->romfs[0]) folders++, text_base = text_base || folder_needs_text_base(m->romfs, locale);
    }
    if (!folders || (folders < 2 && !(stamp && archives) && !text_base)) return 0;
    MergeScan *s = calloc(1, sizeof *s);
    if (!s) return 0;
    snprintf(s->text, sizeof s->text, "Mals/%s", locale);
    // archive[mod_list.n]: the game's text, counted as a writer that is not a folder (merge_scan_add files any message
    // archive name under s->text)
    char *archive = calloc(mod_list.n + 1, 1);
    if (archive && text_base) {
        archive[mod_list.n] = 1;
        s->mod = mod_list.n;
        merge_scan_add(s, "Mals/base.Product.0.sarc.zs");
    }
    for (int i = 0; archive && i < mod_list.n; i++) {
        const ModInfo *m = &mod_list.at[i];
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
    for (int i = 0; i < mod_list.n; i++) {
        ModInfo *m = &mod_list.at[i];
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
void mods_merge_resolve(void) {
    initial_options = cfg_get("TOTK_MODS_OPTIONS");
    if (!initial_options) initial_options = "";
    mods_merge_reset();
    if (!strcmp(cfg_value("TOTK_MODS_MERGE"), "off")) return;

    char base[2048], want[9], got[9], mromfs[2048];
    int has_base = exe_folder(base, sizeof base);
    char *stamp = has_base ? read_merge_stamp(base, got) : NULL;
    int folders = stamp && strstr(stamp, "\nfolder=");
    int enabled_archives = 0;
    for (int i = 0; i < mod_list.n; i++)
        enabled_archives += mod_list.at[i].enabled && mod_list.at[i].problem != MOD_BAD_NAME && (mod_list.at[i].kind & MOD_ARCHIVE);
    // A merge without folders while folder mods share files: the setup merges them (installer/core/modparts.py Merge).
    // Once it has, the stamp lists the folders and the key above holds their names, so a folder added or moved later
    // asks for the merge again.
    int new_folders = 0;
    char *in = !folders && has_base && mod_list.n ? calloc(mod_list.n, 1) : NULL;
    int shared = in ? folder_merge_conflicts(stamp, base, in) : 0;
    if (shared) {
        char names[512] = "";
        for (int i = 0; i < mod_list.n; i++) {
            if (!in[i]) continue;
            new_folders++;
            size_t k = strlen(names);
            snprintf(names + k, sizeof names - k, "%s%s", k ? ", " : "", mod_list.at[i].name);
        }
        rt_log("mods: %s: %d pack, data or message files that another enabled mod or the game's text in %s changes "
               "too; the setup merges them at this start, as a TKMM merge would (served apart, the higher mod's whole "
               "file hides the other's changes, and messages in another language than the game's are never read)",
               names, shared, game_mals_locale());
    }
    free(in);
    if (stamp) {
        for (int i = 0; i < mod_list.n; i++) {
            ModInfo *m = &mod_list.at[i];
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
    for (int i = 0; valid && i < mod_list.n; i++) {
        ModInfo *m = &mod_list.at[i];
        if (!(m->kind & MOD_ARCHIVE) || !m->enabled || m->problem == MOD_BAD_NAME) continue;
        valid = stamp_prepared_romfs(stamp, base, m->name, m->romfs, sizeof m->romfs);
    }
    if (valid && folders) {
        const char *owner = strstr(stamp, "\nowner=");
        if (owner) {
            owner += 7;
            size_t len = strcspn(owner, "\n");
            for (int i = 0; i < mod_list.n; i++) {
                if (mod_list.at[i].enabled && strlen(mod_list.at[i].name) == len && !memcmp(owner, mod_list.at[i].name, len)) {
                    merged_owner_idx = i;
                    break;
                }
            }
        }
        valid = merged_owner_idx >= 0;
    }
    free(stamp);
    if (!valid) {
        for (int i = 0; i < mod_list.n; i++)
            if (mod_list.at[i].kind & MOD_ARCHIVE) mod_list.at[i].romfs[0] = 0;
        merged_pending_count = enabled_archives + folders + new_folders;
        if (!new_folders) merged_pending_key = h;
        return;
    }

    snprintf(merged_romfs_path, sizeof merged_romfs_path, "%s", mromfs);
    for (int i = 0; i < mod_list.n; i++) {
        ModInfo *m = &mod_list.at[i];
        if (!(m->kind & MOD_ARCHIVE) || !m->enabled || m->problem == MOD_BAD_NAME) continue;
        load_options(m);
        m->kind |= MOD_ROMFS;
        char unpacked[2048];
        if (snprintf(unpacked, sizeof unpacked, "%s/build-cache/mods-merged/extracted/%s", base, m->name) >=
                (int)sizeof unpacked || !plat_dir_exists(unpacked))
            unpacked[0] = 0;
        if (unpacked[0]) {
            mods_find_part(unpacked, "exefs", m->exefs, sizeof m->exefs);
            mods_find_part(unpacked, "cheats", m->cheats, sizeof m->cheats);
        }
        mods_read_parts(m, unpacked);
        if (m->problem == MOD_OK && merged_owner_idx < 0) merged_owner_idx = i;
    }
}

int mods_options_changed(void) {
    const char *now = cfg_get("TOTK_MODS_OPTIONS");
    return initial_options && strcmp(initial_options, now ? now : "");
}

int mods_merge_pending(uint32_t *key) {
    int n = merged_pending_count;
    if (n) *key = fnv_mix(*key, merged_pending_key);
    for (const ModInfo *m = mod_list.at; m < mod_list.at + mod_list.n; m++) {
        if (!m->start_enabled || m->problem != MOD_PARTS_LATER) continue;
        *key = fnv_mix(*key, fnv(m->name, strlen(m->name)));   // enough: the setup removes rebuild.skip once joined
        n++;
    }
    return n;
}

void mods_merge_peek(void (*cb)(const char *name, const char *romfs, void *ctx), void *ctx) {
    char base[2048], romfs[2048], key[9];
    if (!strcmp(cfg_value("TOTK_MODS_MERGE"), "off") || !exe_folder(base, sizeof base)) return;
    char *stamp = read_merge_stamp(base, key);
    if (!stamp) return;
    // the archives' prepared folders (prepared=<name>\t<id>), then the shared files merged from them
    for (const char *line = stamp; *line;) {
        const char *end = strchr(line, '\n');
        size_t len = end ? (size_t)(end - line) : strlen(line);
        const char *tab = len > 9 && !memcmp(line, "prepared=", 9) ? memchr(line, '\t', len) : NULL;
        char name[256];
        if (tab && tab - line - 9 < (int)sizeof name) {
            snprintf(name, sizeof name, "%.*s", (int)(tab - line - 9), line + 9);
            if (!mods_listed(cfg_get("TOTK_MODS_DISABLED"), name) &&
                stamp_prepared_romfs(stamp, base, name, romfs, sizeof romfs))
                cb(name, romfs, ctx);
        }
        line = end ? end + 1 : line + len;
    }
    free(stamp);
    if (snprintf(romfs, sizeof romfs, "%s/build-cache/mods-merged/romfs", base) < (int)sizeof romfs &&
        plat_dir_exists(romfs))
        cb("mods-merged", romfs, ctx);
}
