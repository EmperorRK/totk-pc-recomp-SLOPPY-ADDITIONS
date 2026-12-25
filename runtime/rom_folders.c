// The folders next to the game with its UI for another screen shape or with other button prompts, and making a missing one
// (rom_start.h, fs.h).
//
// tools/make_romfs_patches.py makes each folder: romfs-patches, romfs-patches-<style> (input_map.c names them), and for a
// screen that is not 16:9 either name with -<w>x<h> and, for a narrower HUD, -hud21x9 or -hud16x9. The setup makes those
// for the displays it finds. A new monitor or another setting can ask for one that is not there; the game then runs the
// setup's tool itself and the next start loads the folder. The tool writes beside the folder's place and renames at the
// end, so neither a loaded folder nor a second tool at work is disturbed.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "fs.h"
#include "host.h"
#include "platform/platform.h"
#include "rom_start.h"

static void fits(int ok) {
    if (!ok) rt_fatal("RomFS: the path of the game's folder is too long");
}

// ---- where the folders are. Not kept: cfg.c and resolution.c ask before the settings are complete.
void rom_index_path(char out[ROM_DIR]) {
    static const char leaf[] = "romfs-index.bin";
    const char *set = cfg_get("TOTK_ROMFS_INDEX");
    if (set && *set) {
        fits(snprintf(out, ROM_DIR, "%s", set) < ROM_DIR);
        return;
    }
    fits(plat_exe_path(out, ROM_DIR));
    char *sep = plat_last_sep(out), *end = sep ? sep + 1 : out;
    fits(end + sizeof leaf <= out + ROM_DIR);
    memcpy(end, leaf, sizeof leaf);
}

void rom_install_dir(char out[ROM_DIR]) {
    rom_index_path(out);
    char *sep = plat_last_sep(out);
    if (sep) *sep = 0;
    else strcpy(out, ".");
}

int rom_folder_ready(const char *folder) {
    char dir[ROM_DIR], path[ROM_DIR + 300];
    rom_install_dir(dir);
    return snprintf(path, sizeof path, "%s/%s/manifest.tsv", dir, folder) < (int)sizeof path && plat_file_exists(path);
}

// ---- which folder a game resolution takes
// A HUD width that is no narrower than the screen is the full HUD. It is measured on the shape (cfg_shape_size), as the
// setup does (installer/steps.py shape_hud), so sizes of one shape always agree.
const char *rom_hud_suffix(unsigned w, unsigned h) {
    static const struct { const char *set; double ratio; const char *suffix; } width[] = {{"21:9", 21.0 / 9, "-hud21x9"},
                                                                                          {"16:9", 16.0 / 9, "-hud16x9"}};
    unsigned shape[2] = {w, h};
    cfg_shape_size(w, h, shape);
    const char *set = cfg_value("TOTK_HUD_WIDTH");
    for (int i = 0; i < 2; i++)
        if (!strcmp(set, width[i].set))
            return shape[1] && width[i].ratio < 0.99 * shape[0] / shape[1] ? width[i].suffix : "";
    return "";
}

static int shaped_as(const char *prefix, const unsigned size[2], const char *suffix, char name[ROM_NAME]) {
    return snprintf(name, ROM_NAME, "%s-%ux%u%s", prefix, size[0], size[1], suffix) < ROM_NAME && rom_folder_ready(name);
}

int rom_shaped(const char *prefix, unsigned w, unsigned h, int fallback, char name[ROM_NAME]) {
    const unsigned exact[2] = {w, h};   // an older setup made one for each size
    unsigned shape[2] = {w, h};
    int shaped = cfg_shape_size(w, h, shape) && (shape[0] != w || shape[1] != h);
    const char *suffix = rom_hud_suffix(w, h);
    for (;; suffix = "") {
        if (shaped_as(prefix, exact, suffix, name) || (shaped && shaped_as(prefix, shape, suffix, name))) return 1;
        if (!*suffix || !fallback) return 0;
    }
}

int romfs_shaped_ready(unsigned w, unsigned h) { return romfs_shaped_prompts_ready("romfs-patches", w, h); }
int romfs_shaped_prompts_ready(const char *folder, unsigned w, unsigned h) {
    char name[ROM_NAME];
    return rom_shaped(folder, w, h, 1, name);
}

// ---- the tool
// build-cache/rebuild.txt, which the setup writes for its own rebuilds, says where it is: the Python on line 1, "-c" on
// line 2 and the setup's folder on line 4, relative to the install folder for the build kit. In a Linux AppImage install
// line 1 is the AppImage and line 2 "--rebuild": its tools exist only while it runs, so it starts the tool itself when
// its first argument is --make-romfs-patches.
static int read_line(char **at, char **line) {
    if (!**at) return 0;
    *line = *at;
    *at += strcspn(*at, "\n");
    if (**at) *(*at)++ = 0;
    size_t n = strlen(*line);
    if (n && (*line)[n - 1] == '\r') (*line)[n - 1] = 0;
    return 1;
}

static int from_dir(char *out, size_t cap, const char *dir, const char *path, const char *more) {
    int n = plat_path_absolute(path) ? snprintf(out, cap, "%s%s", path, more) : snprintf(out, cap, "%s/%s%s", dir, path, more);
    return n < (int)cap && plat_file_exists(out);
}

static int find_tool(RomMaker *m) {
    char path[ROM_DIR + 40];
    rom_install_dir(m->dir);
    snprintf(path, sizeof path, "%s/build-cache/rebuild.txt", m->dir);
    uint64_t n;
    char *text = (char *)plat_file_read(path, &n), *at = text, *line[4] = {0};
    int lines = 0, ok = 0;
    while (text && lines < 4 && read_line(&at, &line[lines])) lines++;
    if (lines == 4 && !strcmp(line[1], "-c")) {
        ok = from_dir(m->python, sizeof m->python, m->dir, line[0], "") &&
             from_dir(m->script, sizeof m->script, m->dir, line[3], "/tools/make_romfs_patches.py");
    } else if (lines >= 2 && !strcmp(line[1], "--rebuild") && plat_path_absolute(line[0])) {
        ok = from_dir(m->python, sizeof m->python, m->dir, line[0], "");
        strcpy(m->script, "--make-romfs-patches");
    }
    free(text);
    snprintf(m->romfs, sizeof m->romfs, "%s/romfs", m->dir);
    snprintf(path, sizeof path, "%s/romfs.bin", m->romfs);
    return ok && plat_file_exists(path);
}

void rom_maker_add(RomMaker *m, const char *option, const char *value) {
    if (m->n + 3 > (int)(sizeof m->argv / sizeof *m->argv)) rt_fatal("RomFS: too many arguments for the UI layout tool");
    m->argv[m->n++] = option;
    if (value) m->argv[m->n++] = value;
    m->argv[m->n] = NULL;
}

int rom_maker(RomMaker *m, const char *out) {
    m->n = 0;
    if (!find_tool(m)) return 0;
    snprintf(m->version, sizeof m->version, "v%d", rt_game_version);
    rom_maker_add(m, m->python, m->script);
    rom_maker_add(m, "--version", m->version);
    rom_maker_add(m, "--romfs", m->romfs);
    rom_maker_add(m, "--out", out);
    rom_maker_add(m, "--background", NULL);
    return 1;
}

void rom_maker_shape(RomMaker *m, unsigned w, unsigned h) {
    unsigned shape[2] = {w, h};
    cfg_shape_size(w, h, shape);
    snprintf(m->size, sizeof m->size, "%ux%u", shape[0], shape[1]);
    rom_maker_add(m, "--aspect", m->size);
    rom_maker_add(m, "--hud", *rom_hud_suffix(w, h) ? cfg_value("TOTK_HUD_WIDTH") : "full");
}

void rom_maker_prompts(RomMaker *m, const char *folder) {
    const char *style = folder + strlen("romfs-patches-");
    rom_maker_add(m, "--prompts", style);
    // the keyboard prompts show the keys of totk.ini's bind_ lines, as when the setup draws them
    snprintf(m->binds, sizeof m->binds, "%s/totk.ini", m->dir);
    if (!strcmp(style, "pc") && plat_file_exists(m->binds)) rom_maker_add(m, "--binds", m->binds);
}

// The start and the menu's thread both ask, and the game takes a folder in only at its next start: once is enough.
int rom_maker_start(RomMaker *m, const char *key) {
    static PlatMutex lock = PLAT_MUTEX_INIT;
    static char **started;
    static size_t n;
    plat_mutex_lock(&lock);
    int ok = 0;
    for (size_t i = 0; i < n && !ok; i++) ok = !strcmp(started[i], key);
    if (!ok) {
        char **more = realloc(started, (n + 1) * sizeof *more), *copy = strdup(key);
        if (more) started = more;
        ok = more && copy && plat_spawn(m->argv, m->dir);
        if (ok) started[n++] = copy;
        else free(copy);
    }
    plat_mutex_unlock(&lock);
    return ok;
}

// ---- what the menu asks
int romfs_folders_can_prepare(void) {
    static int known;   // 1 no, 2 yes: the install does not change while the game runs
    if (!known) known = 1 + find_tool(&(RomMaker){0});
    return known == 2;
}

int romfs_folders_missing(unsigned w, unsigned h, const char *prompts) {
    char name[ROM_NAME];
    int missing = 0;
    if (cfg_get("TOTK_ROMFS_PATCHES")) return 0;
    if (prompts && !rom_folder_ready(prompts)) missing |= ROMFS_NEED_PROMPTS;
    if (!res_wants_wide_overlay((const unsigned[2]){w, h})) return missing;
    if (!rom_shaped("romfs-patches", w, h, 0, name)) missing |= ROMFS_NEED_LAYOUT;
    if (prompts && !rom_shaped(prompts, w, h, 0, name)) missing |= ROMFS_NEED_SHAPED_PROMPTS;
    return missing;
}

int romfs_folders_prepare(unsigned w, unsigned h, const char *prompts) {
    int missing = romfs_folders_missing(w, h, prompts), started = 0, asked = 0;
    unsigned shape[2] = {w, h};
    if (!missing || !romfs_folders_can_prepare()) return 0;
    if (!cfg_shape_size(w, h, shape)) missing &= ROMFS_NEED_PROMPTS;   // a size of no shape the tool knows
    RomMaker m;
    static const int each[] = {ROMFS_NEED_PROMPTS, ROMFS_NEED_LAYOUT, ROMFS_NEED_SHAPED_PROMPTS};
    for (int i = 0; i < 3; i++) {
        char folder[ROM_NAME], out[ROM_DIR + ROM_NAME], plain[ROM_DIR + ROM_NAME];
        int what = each[i];
        if (!(missing & what)) continue;
        asked++;
        const char *prefix = what == ROMFS_NEED_LAYOUT ? "romfs-patches" : prompts;
        if (what == ROMFS_NEED_PROMPTS) snprintf(folder, sizeof folder, "%s", prefix);
        else snprintf(folder, sizeof folder, "%s-%ux%u%s", prefix, shape[0], shape[1], rom_hud_suffix(w, h));
        rom_install_dir(plain);
        snprintf(out, sizeof out, "%.*s/%s", ROM_DIR, plain, folder);
        if (!rom_maker(&m, out)) continue;
        if (what != ROMFS_NEED_PROMPTS) rom_maker_shape(&m, w, h);
        if (what != ROMFS_NEED_LAYOUT) rom_maker_prompts(&m, prompts);
        // For another shape only the UI archive differs: the fonts are linked from the 16:9 folder, when there is one yet.
        snprintf(plain, sizeof plain, "%s/%s", m.dir, prefix);
        if (what == ROMFS_NEED_SHAPED_PROMPTS && !(missing & ROMFS_NEED_PROMPTS)) rom_maker_add(&m, "--reuse", plain);
        started += rom_maker_start(&m, folder);
    }
    if (asked)
        rt_log("RomFS overlay: making %d missing folder%s for %ux%u%s%s in the background (%d failed to start; %s)", asked,
               asked == 1 ? "" : "s", w, h, prompts ? ", prompts " : "", prompts ? prompts + strlen("romfs-patches-") : "",
               asked - started, m.script);
    return started && started == asked;
}
