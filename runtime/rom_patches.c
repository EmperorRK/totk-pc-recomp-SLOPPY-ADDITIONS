// The port's own changes to the game's files, made beforehand by tools/make_romfs_patches.py: which folder of them a start
// loads (rom_folders.c finds them), and what becomes of it when a mod brings the same files.
//
// One folder is loaded as a whole: romfs-patches with the game's own button prompts, or the one with Xbox, PlayStation or
// keyboard prompts; each of them also for another screen shape than 16:9. TOTK_ROMFS_PATCHES names another folder, "0"
// none. The game reads its UI archive and fonts once at its start, so a changed setting waits for the next one.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "fs.h"
#include "fs_mount.h"
#include "host.h"
#include "input_map.h"
#include "mods.h"
#include "ov.h"
#include "rom_files.h"
#include "rom_start.h"
#include "sha256.h"

enum { ROW = 8192, PATH = 8200 };

// ---- manifest.tsv: name, size, SHA-256, the original's SHA-256 ("-" for a file the game lacks), setting
typedef struct { const char *name, *sha, *original, *setting; uint64_t size; } Row;

static int is_sha(const char *s) { return strlen(s) == 64 && strspn(s, "0123456789abcdef") == 64; }

// Takes the line apart in place. 0 when it is none.
static int read_row(char *line, Row *r) {
    char *part[5] = {line, NULL, NULL, NULL, NULL}, *end;
    line[strcspn(line, "\r\n")] = 0;
    for (int i = 1; i < 5; i++) {
        char *tab = strchr(part[i - 1], '\t');
        if (!tab) break;
        *tab = 0, part[i] = tab + 1;
    }
    if (!part[3] || !fs_path_ok(line) || !is_sha(part[2]) || (!is_sha(part[3]) && strcmp(part[3], "-"))) return 0;
    *r = (Row){line, part[2], part[3], part[4] ? part[4] : "", strtoull(part[1], &end, 10)};
    return *part[1] >= '0' && *part[1] <= '9' && !*end;
}

// The next row of m: 1, 0 at the end, -1 for a line that is no row.
static int next_row(FILE *m, char line[ROW], Row *r) {
    while (fgets(line, ROW, m))
        if (!strchr("#\r\n", *line)) return read_row(line, r) ? 1 : -1;
    return 0;
}

static FILE *open_manifest(const char *dir, char path[PATH]) {
    rom_need(snprintf(path, PATH, "%s/manifest.tsv", dir) < PATH, "overlay path");
    return fopen(path, "rb");
}

// Rows of romfs-patches that a setting leaves out.
static int switched_off(const char *setting) {
    static const char *const each[][2] = {{"ai_turn_fix", "TOTK_AI_TURN_FIX"}, {"shutter_fix", "TOTK_SHUTTER_FIX"},
                                          {"fast_quick_menu", "TOTK_FAST_QUICK_MENU"}};
    for (int i = 0; i < 3; i++)
        if (!strcmp(setting, each[i][0])) return !cfg_bool(each[i][1]);
    return 0;
}

// What is wrong with one row's file, in why; else its overlay goes into l.
static int load_row(const char *dir, const Row *r, int from, OverlayList *l, char *why, size_t cap) {
    char path[PATH], hex[65];
    Overlay o = {.file = rom_find(&rom, r->name), .name = r->name, .path = path, .from = from, .mod = -1};
    int adds = !strcmp(r->original, "-");
    if (o.file == ROM_NONE && !adds)
        return snprintf(why, cap, "%s/manifest.tsv names %s, which the RomFS lacks; a new file has \"-\" as its original's "
                        "SHA-256", dir, r->name), 0;
    if (o.file != ROM_NONE && adds)
        return snprintf(why, cap, "%s/manifest.tsv adds %s, which the RomFS already has; give its original's SHA-256", dir,
                        r->name), 0;
    if (!adds) {
        RomFile game = rom_file(&rom, o.file);
        if (!rom_image_sha(game.offset, game.size, hex) || strcmp(hex, r->original))
            return snprintf(why, cap, "the original of %s has SHA-256 %s, %s/manifest.tsv says %s", r->name, hex, dir,
                            r->original), 0;
    }
    if (snprintf(path, sizeof path, "%s/%s", dir, r->name) >= (int)sizeof path || !rom_stamp(path, &o.id))
        return snprintf(why, cap, "%s missing", path), 0;
    if (o.id.size != r->size)
        return snprintf(why, cap, "%s has %llu bytes, its manifest says %llu", path, (unsigned long long)o.id.size,
                        (unsigned long long)r->size), 0;
    if (!rom_file_sha(path, hex) || strcmp(hex, r->sha))
        return snprintf(why, cap, "%s has SHA-256 %s, its manifest says %s", path, hex, r->sha), 0;
    overlay_add(l, &o);
    return 1;
}

// Adds every file of the folder to l. All are checked, with the game's file each was made from. One that fails stops the
// game; when optional, the folder is left out and 0 returned.
static int load_folder(const char *dir, int from, int optional, OverlayList *l) {
    char path[PATH], line[ROW], why[2 * PATH];
    FILE *m = open_manifest(dir, path);
    if (!m) {
        rt_log("RomFS overlay: none (%s)", path);
        return 1;
    }
    uint64_t t0 = plat_now_ns(), bytes = 0;
    OverlayList mine = {0};
    Row r;
    int got, ok = 1;
    while (ok && (got = next_row(m, line, &r))) {
        if (got < 0) ok = 0, snprintf(why, sizeof why, "%s has a line that is no file", path);
        else if (from != FROM_PORT || !switched_off(r.setting)) ok = load_row(dir, &r, from, &mine, why, sizeof why);
    }
    fclose(m);
    if (!ok) {
        if (!optional) rt_fatal("RomFS overlay: %s", why);
        rt_log("RomFS overlay: %s", why);
        overlay_free(&mine);
        return 0;
    }
    for (size_t k = 0; k < mine.n; k++) {
        const Overlay *o = &mine.at[k];
        bytes += o->id.size;
        if (k < 16)
            rt_log("RomFS overlay: %s (%llu bytes) %s", o->name, (unsigned long long)o->id.size,
                   o->file == ROM_NONE ? "is added" : "replaces the original");
    }
    if (mine.n > 16) rt_log("RomFS overlay: %zu files from %s (%zu not listed)", mine.n, dir, mine.n - 16);
    if (mine.n)
        rt_log("RomFS overlay: %s checked, %zu files, %.1f MiB in %.2f s", dir, mine.n, (double)bytes / 1048576,
               (double)(plat_now_ns() - t0) / 1e9);
    overlay_join(l, &mine);
    return 1;
}

int rom_layout_archive(const char *name) {
    static const char head[] = "UI/LayoutArchive/Common.Product.";
    return !strncmp(name, head, sizeof head - 1) && rom_ends(name, ".Nin_NX_NVN.blarc.zs");
}

// ---- the port's changes on a mod's copy of a file
// The tool can also make its changes on a mod's file. The result is kept in the profile, in a folder named after the mod's
// files (their SHA-256): a changed mod file has another folder, which is not there yet. The tool then makes it in the
// background and the next start uses it. Its manifest names the mod's file as the original.
typedef struct { const char *name, *path; char sha[65], made[PATH]; } ModFile;

static int find_made(const char *dir, ModFile *f) {
    char path[PATH], line[ROW], hex[65];
    FILE *m = open_manifest(dir, path);
    Row r;
    int ok = 0;
    while (m && !ok && next_row(m, line, &r) > 0)
        ok = !strcmp(r.name, f->name) && !strcmp(r.original, f->sha) &&
             snprintf(f->made, sizeof f->made, "%s/%s", dir, r.name) < (int)sizeof f->made && rom_file_sha(f->made, hex) &&
             !strcmp(hex, r.sha);
    if (m) fclose(m);
    return ok;
}

static void serve_made(const Overlay *o, const char *made, const char *with) {
    PlatFileId id;
    rom_need(rom_stamp(made, &id), "file made from a mod's");
    rt_log("RomFS overlay: %s: its %s with %s (%s)", rom_owner(o), o->name, with, made);
    overlay_serve(&overlays, o->file, o->name, made, &id);
}

// <profile>/<kind>/<of>/<first 16 digits of sha>, for the tool to make: its folder is there already.
static void made_dir(char out[PATH], const char *kind, const char *of, const char *sha) {
    rom_need(snprintf(out, PATH, "%s/%s/%s", rt_config()->profile, kind, of) < PATH - 20, "path of a file made from a mod's");
    plat_file_mkdir_p(out);
    snprintf(out + strlen(out), 20, "/%.16s", sha);
}

// The UI layout archive holds the 60 fps fix of the quick menu's background and the layout of another screen shape. A mod
// with an archive of its own (many are) would take the UI back to 16:9, stretched. mod_layout = 0 leaves it so.
static void layout_on_mod(unsigned w, unsigned h, int wide) {
    const char *set = cfg_get("TOTK_MOD_LAYOUT"), *what = wide ? "60 fps and UI layout" : "60 fps";
    uint64_t file = rom_match(&rom, "UI/LayoutArchive/Common.Product.", ".Nin_NX_NVN.blarc.zs", 0);
    const Overlay *o = file == ROM_NONE ? NULL : overlay_find(&overlays, file, NULL);
    if (!o || o->mod < 0 || (set && !strcmp(set, "0"))) return;
    ModFile f = {.name = o->name, .path = o->path};
    char dir[PATH], shape[64] = "16x9", with[64];
    if (!rom_file_sha(o->path, f.sha)) {
        rt_log("RomFS overlay: %s: cannot read %s; the mod's UI layout stays as it ships", rom_owner(o), o->path);
        return;
    }
    if (wide) {
        unsigned s[2] = {w, h};
        cfg_shape_size(w, h, s);
        snprintf(shape, sizeof shape, "%ux%u%s", s[0], s[1], rom_hud_suffix(w, h));
    }
    made_dir(dir, "layout", shape, f.sha);
    if (find_made(dir, &f)) {
        snprintf(with, sizeof with, "the port's %s edits", what);
        serve_made(o, f.made, with);
        return;
    }
    RomMaker m;
    if (!rom_maker(&m, dir)) {
        rt_log("RomFS overlay: %s replaces the UI layout archive; its UI keeps the mod's own layout (no setup tools next to "
               "the game to add the port's edits: tools/make_romfs_patches.py --archive)", rom_owner(o));
        return;
    }
    rom_maker_add(&m, "--archive", o->path);
    if (wide) rom_maker_shape(&m, w, h);
    rt_log("RomFS overlay: %s replaces the UI layout archive; %s the port's %s edits on it in the background for the next "
           "start (%s)", rom_owner(o), rom_maker_start(&m, dir) ? "making" : "could not start making", what, dir);
}

// ---- the button prompts
// The prompts (input_map.c input_prompts_folder) for each pad layout and what the start found: the folder with them, for
// the shape of the screen, and whether it is there.
static struct { const char *name; char dir[ROM_NAME]; int ready; } styles[7];
static struct { const char *wanted, *loaded; int off; } prompts;   // off: ROMFS_PROMPTS_*, why wanted is not loaded
static int patches;

const char *romfs_prompts(void) { return prompts.loaded; }
int romfs_patches_loaded(void) { return patches; }
int romfs_prompts_ready(const char *folder) {
    for (size_t i = 0; folder && i < sizeof styles / sizeof *styles; i++)
        if (styles[i].name && !strcmp(styles[i].name, folder)) return styles[i].ready;
    return 0;
}
int romfs_prompts_off(const char *folder) {
    return folder && prompts.wanted && !strcmp(folder, prompts.wanted) ? prompts.off : ROMFS_PROMPTS_OK;
}

static void find_styles(unsigned w, unsigned h, int wide) {
    static const char *const layouts[] = {"nintendo", "xbox", "western"};
    for (int i = 0; i < 7; i++) {
        const char *name = i == 6 ? input_prompts_folder(PROMPTS_PC, 0)
                                  : input_prompts_folder(i < 3 ? PROMPTS_XBOX : PROMPTS_PLAYSTATION, layouts[i % 3]);
        styles[i].name = name;
        if (!name) continue;
        if (!wide) snprintf(styles[i].dir, sizeof styles[i].dir, "%s", name);
        styles[i].ready = wide ? rom_shaped(name, w, h, 1, styles[i].dir) : rom_folder_ready(name);
    }
}

// The prompts on the mods' copies of their files (the UI archive, and the messages where a letter is named), which win:
// the prompts' other files, the fonts, would not fit them. 1 when they are served, 0 when they are being made, -1
// when that cannot be.
enum { MOD_FILES = 16 };   // the UI archive and the messages of each language
static struct { ModFile *at; int n; } swaps;

static const Overlay *strongest(const OverlayList *l, uint64_t file) {
    const Overlay *best = NULL;
    for (size_t k = 0; k < l->n; k++)
        if (l->at[k].file == file && (!best || overlay_beats(&l->at[k], best))) best = &l->at[k];
    return best;
}

// The next file from *k on of the prompts' folder that a mod has too, and the mod's; the size table is no such file, as
// rom_sizes.c joins them.
static const Overlay *next_clash(const OverlayList *port, const OverlayList *mods, size_t *k) {
    while (*k < port->n) {
        const Overlay *o = &port->at[(*k)++], *theirs;
        if (o->file != ROM_NONE && strcmp(o->name, rom_sizes_name()) && (theirs = strongest(mods, o->file))) return theirs;
    }
    return NULL;
}

static int prompts_on_mods(const OverlayList *port, const OverlayList *mods, const char *folder, const char *shaped,
                           unsigned w, unsigned h, int wide) {
    ModFile *f = calloc(MOD_FILES, sizeof *f);
    rom_need(f != NULL, "files made from a mod's");
    swaps.at = f;
    Sha256 all;
    sha256_init(&all);
    int n = 0;
    size_t k = 0;
    for (const Overlay *o; (o = next_clash(port, mods, &k)); n++) {
        if (n == MOD_FILES || (!rom_layout_archive(o->name) && strncmp(o->name, "Mals/", 5))) {
            rt_log("RomFS overlay: %s from %s: the button prompts are not made on a mod's copy of it", o->name, rom_owner(o));
            return -1;
        }
        f[n].name = rom_file(&rom, o->file).name, f[n].path = o->path;
        if (!rom_file_sha(o->path, f[n].sha)) return -1;
        sha256_update(&all, f[n].name, strlen(f[n].name) + 1);
        sha256_update(&all, f[n].sha, sizeof f[n].sha);
    }
    uint8_t sum[32];
    char key[17], dir[PATH];
    sha256_final(&all, sum);
    for (int i = 0; i < 8; i++) snprintf(key + 2 * i, 3, "%02x", sum[i]);
    made_dir(dir, "prompts-mods", shaped, key);
    int whole = 1;
    for (int i = 0; i < n && whole; i++) whole = find_made(dir, &f[i]);
    if (whole) {
        swaps.n = n;
        return 1;
    }
    RomMaker m;
    if (!rom_maker(&m, dir)) {
        rt_log("RomFS overlay: no setup tools next to the game to put the button prompts on the RomFS mods' files "
               "(tools/make_romfs_patches.py --prompts --archive --mals)");
        return -1;
    }
    char fonts[ROM_DIR + ROM_NAME];
    snprintf(fonts, sizeof fonts, "%s/%s", m.dir, shaped);
    rom_maker_prompts(&m, folder);
    rom_maker_add(&m, "--reuse", fonts);
    for (int i = 0; i < n; i++) rom_maker_add(&m, rom_layout_archive(f[i].name) ? "--archive" : "--mals", f[i].path);
    if (wide) rom_maker_shape(&m, w, h);
    if (!rom_maker_start(&m, dir)) {
        rt_log("RomFS overlay: could not start putting the button prompts on the RomFS mods' files (%s)", dir);
        return -1;
    }
    rt_log("RomFS overlay: putting the button prompts on %d file%s of the RomFS mods in the background for the next start "
           "(%s)", n, n == 1 ? "" : "s", dir);
    return 0;
}

static int serve_swaps(void) {   // 1 when the UI archive is one of them: it has the layout's changes too
    int layout = 0;
    for (int i = 0; i < swaps.n; i++) {
        const Overlay *o = overlay_find(&overlays, rom_find(&rom, swaps.at[i].name), swaps.at[i].name);
        if (!o) continue;
        layout |= rom_layout_archive(o->name);
        serve_made(o, swaps.at[i].made, "the button prompts");
    }
    free(swaps.at);
    swaps.at = NULL;
    return layout;
}

// ---- all of it
// The imported 1.4.3 Brazilian Portuguese texts on an older game (tools/import_ptbr.py), when that language is chosen:
// over the port's files, below TOTK_ROMFS_MODS and every mod.
static void portuguese(void) {
    static const char name[] = "Mals/EUen.Product.121.sarc.zs";
    char path[ROM_DIR];
    Overlay o = {.file = rom_find(&rom, name), .name = name, .path = path, .from = FROM_LIST, .mod = -1, .part = -1};
    if (o.file == ROM_NONE || !ov_pt_br_pack_active() || !ov_pt_br_pack_path(path, sizeof path) || !rom_stamp(path, &o.id))
        return;
    overlay_add(&overlays, &o);
    rt_log("RomFS overlay: 1.4.3 Brazilian Portuguese text (%s, %llu bytes) replaces %s", path,
           (unsigned long long)o.id.size, name);
}

// The folder with the game's own prompts: the one the settings name, the one of the screen's shape, or romfs-patches. ""
// for none.
static void plain_folder(const char *set, unsigned w, unsigned h, char out[PATH], int *wide) {
    char dir[ROM_DIR], name[ROM_NAME];
    unsigned shape[2] = {w, h};
    rom_install_dir(dir);
    *wide = 0, *out = 0;
    if (set) {
        if (strcmp(set, "0")) rom_need(snprintf(out, PATH, "%s", set) < PATH, "overlay path");
        return;
    }
    if (rom_folder_ready("romfs-patches")) snprintf(out, PATH, "%s/romfs-patches", dir);
    if (!res_wants_wide_overlay((const unsigned[2]){w, h})) return;
    cfg_shape_size(w, h, shape);
    if (!rom_shaped("romfs-patches", w, h, 1, name)) {
        rt_log("RomFS overlay: no %s for this game resolution, the UI keeps its 16:9 layout (run the setup again, or "
               "tools/make_romfs_patches.py --aspect %ux%u)", name, shape[0], shape[1]);
        return;
    }
    snprintf(out, PATH, "%s/%s", dir, name);
    *wide = 1;
    rt_log("RomFS overlay: the UI layout for %ux%u from %s", w, h, name);
    if (!rom_ends(name, rom_hud_suffix(w, h)))
        rt_log("RomFS overlay: the selected HUD layout is missing; using the full HUD (an install makes it in the background "
               "below; a source build: tools/make_romfs_patches.py --aspect %ux%u --hud %s)", shape[0], shape[1],
               cfg_value("TOTK_HUD_WIDTH"));
}

static int load_prompts(const char *set, unsigned w, unsigned h, int wide, const char *style, const char **shaped,
                        OverlayList *port) {
    char dir[ROM_DIR], path[PATH];
    if (!prompts.wanted) return 0;
    for (int i = 0; i < 7; i++) if (styles[i].name && !strcmp(styles[i].name, prompts.wanted)) *shaped = styles[i].dir;
    int ready = romfs_prompts_ready(prompts.wanted);
    prompts.off = set ? ROMFS_PROMPTS_PATCHES : ready ? ROMFS_PROMPTS_OK : wide ? ROMFS_PROMPTS_SHAPE : ROMFS_PROMPTS_MISSING;
    if (prompts.off == ROMFS_PROMPTS_OK) {
        if (wide && !rom_ends(*shaped, rom_hud_suffix(w, h)))
            rt_log("RomFS overlay: the %s prompts have no selected HUD layout; their full HUD loads instead (an install "
                   "makes it in the background below)", style);
        rom_install_dir(dir);
        snprintf(path, sizeof path, "%s/%s", dir, *shaped);
        if (load_folder(path, FROM_PORT, 1, port)) {
            rt_log("RomFS overlay: %s button prompts (%s)", style, path);
            return 1;
        }
        prompts.off = ROMFS_PROMPTS_FAILED;
        rt_log("RomFS overlay: %s failed its check (run the setup again); romfs-patches loads instead", path);
        return 0;
    }
    if (prompts.off == ROMFS_PROMPTS_SHAPE)
        snprintf(path, sizeof path, "the game resolution has no %s (tools/make_romfs_patches.py --prompts %s --aspect)",
                 *shaped, prompts.wanted + strlen("romfs-patches-"));
    else
        snprintf(path, sizeof path, "%s", set ? "TOTK_ROMFS_PATCHES is set"
                                              : "their folder has no manifest.tsv (run the setup again)");
    rt_log("RomFS overlay: %s button prompts are asked for, but %s; Switch prompts stay", style, path);
    return 0;
}

void rom_patches_load(void) {
    const char *set = cfg_get("TOTK_ROMFS_PATCHES"), *list = cfg_get("TOTK_ROMFS_MODS"), *shaped = "";
    const char *pad = cfg_value("TOTK_PAD_LAYOUT");
    unsigned out[2], asked[2];
    char plain[PATH];
    int wide, pick = input_prompts_pick(cfg_get("TOTK_PROMPTS"), pad);
    const char *style = pick == PROMPTS_PC ? "keyboard and mouse" : pick == PROMPTS_PLAYSTATION ? "PlayStation" : "Xbox";
    OverlayList port = {0}, mods = {0};
    res_wanted(out);
    plain_folder(set, out[0], out[1], plain, &wide);
    find_styles(out[0], out[1], wide);
    prompts.wanted = input_prompts_folder(pick, pad);
    int with_prompts = load_prompts(set, out[0], out[1], wide, style, &shaped, &port);
    if (!with_prompts && *plain) load_folder(plain, FROM_PORT, 0, &port);
    // What the settings ask for and the install lacks is made for the next start. The size is the one asked for: without
    // its layout the game draws 16:9 this time (resolution.c shape_fallback).
    if (!cfg_screen_size(asked)) res_asked(asked);
    romfs_folders_prepare(asked[0], asked[1], prompts.wanted);

    if (list && *list && strcmp(list, "0")) load_folder(list, FROM_LIST, 0, &mods);
    rom_mods_find(&mods);
    size_t k = 0;
    const Overlay *clash = with_prompts ? next_clash(&port, &mods, &k) : NULL;
    if (clash) {
        int made = prompts_on_mods(&port, &mods, prompts.wanted, shaped, out[0], out[1], wide);
        if (made <= 0) {
            rt_log("RomFS overlay: a RomFS mod replaces %s, which the %s prompts change too; Switch prompts stay%s",
                   clash->name, style, made ? "" : " this start");
            prompts.off = made ? ROMFS_PROMPTS_MODS : ROMFS_PROMPTS_MODS_MAKING;
            with_prompts = 0;
            overlay_free(&port);
            if (*plain) load_folder(plain, FROM_PORT, 0, &port);
        }
    }
    if (with_prompts) prompts.loaded = prompts.wanted;
    patches = port.n != 0;
    int layout = 0;
    for (size_t i = 0; i < port.n; i++) layout |= rom_layout_archive(port.at[i].name);
    portuguese();
    overlay_join(&overlays, &port);
    overlay_join(&overlays, &mods);
    for (size_t i = 0; i < overlays.n; i++)
        if (!strcmp(overlays.at[i].name, rom_sizes_name())) rom_sizes_shipped(overlays.at[i].path, overlays.at[i].mod, 0);
    rom_mods_settle();
    if (!serve_swaps() && layout) layout_on_mod(out[0], out[1], wide);
}
