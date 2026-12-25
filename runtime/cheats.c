// The cheats in the mods' cheat files (cheats.h).
//
// The file is named after the game's version: the first 8 bytes of main's build id in hex, in any case. A cheat is a line
// [name], or {name} for one that is always on, and words of 8 hex digits below it. Its switch is the setting
// TOTK_CHEAT_<hash>, the hash of "<mod's folder>/<name>", so two mods may have a cheat of one name; where one file has a
// name more than once, the later ones count as "<name>#2", "#3" and so on.
//
// The game's instructions are compiled C, so a cheat cannot change them while the game runs. When the game is built,
// tools/cheats.py makes a patch set cheat_<hash> of each such cheat, and writes what it found to
// build-cache/cheats.status, a line per cheat: hash, hash of its words, kind, buttons, note, with tabs between. A cheat
// without a line, or with other words than its line says, is newer than the build. If it only changes data it runs all
// the same, else it waits for the next build (mods_rebuild.c).
#include "cheats.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "cfg.h"
#include "cheat_vm.h"
#include "fnv.h"
#include "host.h"
#include "input.h"
#include "mods.h"
#include "platform/platform.h"

typedef struct {
    CheatInfo info;
    uint32_t *words, words_hash;
    int n, cap;
    int nth;         // of its name in its file, from 1
    int set;         // its patch set, -1 without
    int32_t on;
    char note[160];
} Cheat;

static Cheat *cheats;
static int cheats_n;
static int each_frame;          // some cheat needs cheats_frame
static char file_name[32];
static uint64_t code_size;      // main's instructions, from its start, with the padding behind them

// p with room for one more behind the n there; cap doubles
static void *grown(void *p, int n, int *cap, size_t size) {
    if (n < *cap) return p;
    *cap = *cap ? *cap * 2 : 32;
    p = realloc(p, size * (size_t)*cap);
    if (!p) rt_fatal("cheats: out of memory");
    return p;
}

// ---- the files
static char *trim(char *s) {
    s += strspn(s, " \t");
    size_t n = strlen(s);
    while (n && strchr(" \t", s[n - 1])) s[--n] = 0;
    return s;
}

// Adds the cheats of a file's text, which it takes apart. mod is kept.
static void parse(char *text, const char *mod) {
    static int cap;
    int first = cheats_n;
    if (!strncmp(text, "\xEF\xBB\xBF", 3)) text += 3;
    for (char *next, *line = strtok_r(text, "\r\n", &next); line; line = strtok_r(NULL, "\r\n", &next)) {
        line = trim(line);
        size_t len = strlen(line);
        if (len > 1 && strchr("[{", line[0]) && strchr("]}", line[len - 1])) {
            line[len - 1] = 0;
            cheats = grown(cheats, cheats_n, &cap, sizeof *cheats);
            Cheat *c = &cheats[cheats_n];
            *c = (Cheat){.info = {.name = strdup(trim(line + 1)), .mod = mod}, .nth = 1, .set = -1};
            if (!c->info.name) rt_fatal("cheats: out of memory");
            if (line[0] == '{') c->info.kind = CHEAT_MASTER;
            for (int i = first; i < cheats_n; i++) c->nth += !strcmp(cheats[i].info.name, c->info.name);
            cheats_n++;
        } else if (cheats_n > first) {
            Cheat *c = &cheats[cheats_n - 1];
            for (size_t digits; *(line += strspn(line, " \t")); line += strcspn(line, " \t")) {
                digits = strspn(line, "0123456789abcdefABCDEF");
                if (digits < 8 || (line[8] && !strchr(" \t", line[8]))) continue;   // a comment
                c->words = grown(c->words, c->n, &c->cap, sizeof *c->words);
                c->words[c->n++] = (uint32_t)strtoul(line, NULL, 16);
            }
        }
    }
}

typedef struct { const char *folder; char *path; size_t cap; } Search;

static int is_file(const char *name, int kind, uint64_t size, void *ctx) {
    (void)size;
    Search *s = ctx;
    if (kind != PLAT_FS_FILE || strcasecmp(name, file_name)) return 1;
    snprintf(s->path, s->cap, "%s/%s", s->folder, name);
    return 0;
}

// Reads the enabled mods' files, in the order of the Mods tab; how many mods had one
static int read_files(void) {
    int files = 0;
    mods_scan();
    for (int i = 0; i < mods_count(); i++) {
        const ModInfo *m = mods_at(i);
        char path[PLAT_PATH_MAX] = "";
        uint64_t n;
        if (!m->enabled || m->problem != MOD_OK || !m->cheats[0]) continue;
        plat_fs_list(m->cheats, is_file, &(Search){m->cheats, path, sizeof path});
        if (!path[0]) continue;
        char *text = (char *)plat_file_read(path, &n), *mod = strdup(m->name);
        if (text && mod) parse(text, mod), files++;
        else rt_log("cheats: %s: cannot read %s", m->name, path);
        free(text);
    }
    return files;
}

// ---- what each cheat is
// Of a cheat that the build does not know: its kind, by its instructions
static CheatKind classify(Cheat *c) {
    int real = 0, len;
    for (int i = 0; i < c->n; i += len) {
        const uint32_t *w = &c->words[i];
        if (!(len = cheat_vm_length(w, c->n - i))) {
            snprintf(c->note, sizeof c->note, "opcode %08X is cut short", w[0]);
            return CHEAT_UNSUPPORTED;
        }
        // A number stored in main (instruction 0, region 0) at a place where its instructions are
        if (!(w[0] & 0xF0F00000) && ((uint64_t)(w[0] & 0xFF) << 32 | w[1]) < code_size) return CHEAT_REBUILD;
        if (cheat_vm_refuses(w, c->note, sizeof c->note)) return CHEAT_UNSUPPORTED;
        if (w[0] >> 28 != 2 || i) real = 1;   // some titles hold a lone end
    }
    return real ? CHEAT_DATA : CHEAT_HEADING;
}

// Of one that it knows: what tools/cheats.py found. 0 when the status has no line for these words.
static int from_status(Cheat *c, const char *status, uint32_t name_hash) {
    static const struct { const char *name; CheatKind kind; } kinds[] = {
        {"code", CHEAT_CODE}, {"key", CHEAT_KEY}, {"master", CHEAT_MASTER}, {"restore", CHEAT_RESTORE},
        {"heading", CHEAT_HEADING}, {"data", CHEAT_DATA},
    };
    char start[24], kind[16] = "", set[24];
    int note = 0;
    size_t len = (size_t)snprintf(start, sizeof start, "%08X\t%08X\t", name_hash, c->words_hash);
    const char *line = status;
    while (line && strncmp(line, start, len)) line = (line = strchr(line, '\n')) ? line + 1 : NULL;
    if (!line) return 0;
    line += len;
    sscanf(line, "%15[^\t\r\n]\t%x%n", kind, &c->info.buttons, &note);
    c->info.kind = CHEAT_UNSUPPORTED;
    for (size_t i = 0; i < sizeof kinds / sizeof *kinds; i++)
        if (!strcmp(kind, kinds[i].name)) c->info.kind = kinds[i].kind;
    if (note && line[note] == '\t') snprintf(c->note, sizeof c->note, "%.*s", (int)strcspn(line + note + 1, "\r\n"), line + note + 1);
    if (c->info.kind == CHEAT_CODE || c->info.kind == CHEAT_KEY || c->info.kind == CHEAT_MASTER) {
        snprintf(set, sizeof set, "cheat_%08x", name_hash);
        c->set = rt_patch_set(set);
        if (c->set < 0 && c->info.kind != CHEAT_MASTER) c->info.kind = CHEAT_REBUILD;
    }
    return 1;
}

static uint32_t hash_words(const Cheat *c) {   // of their text, a space between two
    uint32_t h = FNV_START;
    char word[12];
    for (int i = 0; i < c->n; i++) {
        snprintf(word, sizeof word, " %08X", c->words[i]);
        for (const char *p = word + !i; *p; p++) h = fnv_mix(h, (uint8_t)*p);
    }
    return h;
}

// The cheat's kind, setting and switch
static void set_up(Cheat *c, const char *status) {
    char name[1024];
    int always = c->info.kind == CHEAT_MASTER;
    int n = snprintf(name, sizeof name, c->nth > 1 ? "%s/%s#%d" : "%s/%s", c->info.mod, c->info.name, c->nth);
    uint32_t hash = fnv(name, n < (int)sizeof name ? (size_t)n : sizeof name - 1);
    snprintf(c->info.key, sizeof c->info.key, "TOTK_CHEAT_%08X", hash);
    c->words_hash = hash_words(c);
    if (!from_status(c, status, hash)) c->info.kind = classify(c);
    if (always && c->info.kind == CHEAT_DATA) c->info.kind = CHEAT_MASTER;
    c->info.note = c->note;
    const char *setting = cfg_get(c->info.key);
    c->on = c->info.kind == CHEAT_MASTER || (setting && *setting && strcmp(setting, "0"));
    if (c->set >= 0 && c->info.kind == CHEAT_CODE) rt_patch_switch(c->set, c->on);
    if (c->set >= 0 && c->info.kind == CHEAT_KEY) rt_patch_switch(c->set, 0);
    each_frame |= c->info.kind == CHEAT_KEY || c->info.kind == CHEAT_DATA || (c->info.kind == CHEAT_MASTER && c->set < 0);
    // The menu's font has no numero sign, which many names begin with
    for (char *sign = (char *)c->info.name; (sign = strstr(sign, "\xE2\x84\x96"));) {
        memcpy(sign, "No", 2);
        memmove(sign + 2, sign + 3, strlen(sign + 3) + 1);
    }
}

void cheats_init(void) {
    const RtLoaded *game = ldr_count() ? ldr_module(0) : NULL;
    char path[PLAT_PATH_MAX];
    int kinds[CHEAT_UNSUPPORTED + 1] = {0}, on = 0, repeated = 0;
    uint64_t n;
    if (!game || !*mods_main_build_id()) return;
    snprintf(file_name, sizeof file_name, "%.16s.txt", mods_main_build_id());
    for (char *c = file_name; *c != '.'; c++) *c = (char)toupper((unsigned char)*c);
    code_size = (game->text_end + 0xFFF) & ~0xFFFull;
    cheat_vm_main(game->base, game->size);
    int files = read_files();
    char *status = NULL, *end = files && plat_exe_path(path, sizeof path) ? plat_last_sep(path) : NULL;
    if (end) {
        snprintf(end + 1, sizeof path - (size_t)(end + 1 - path), "build-cache/cheats.status");
        status = (char *)plat_file_read(path, &n);
    }
    for (int i = 0; i < cheats_n; i++) {
        set_up(&cheats[i], status);
        kinds[cheats[i].info.kind]++;
        on += cheats[i].on && cheats[i].info.kind != CHEAT_HEADING;
        repeated |= cheats[i].nth > 1;
    }
    free(status);
    if (!files) rt_log("cheats: no enabled mod holds cheats/%s", file_name);
    mods_rebuild_start();   // for the mods' patch files too
    if (!files) return;
    rt_log("cheats: %s in %d mods: %d cheats, %d on; %d code, %d while buttons are held, %d data, %d master, %d restore, "
           "%d headings, %d wait for a rebuild, %d not supported%s", file_name, files, cheats_n, on, kinds[CHEAT_CODE],
           kinds[CHEAT_KEY], kinds[CHEAT_DATA], kinds[CHEAT_MASTER], kinds[CHEAT_RESTORE], kinds[CHEAT_HEADING],
           kinds[CHEAT_REBUILD], kinds[CHEAT_UNSUPPORTED], repeated ? " (repeated names numbered)" : "");
}

int cheats_waiting(uint32_t *key) {
    int waiting = 0;
    for (const Cheat *c = cheats; c < cheats + cheats_n; c++) {
        if (c->info.kind != CHEAT_REBUILD) continue;
        waiting++;
        *key = fnv_mix(fnv_mix(*key, fnv(c->info.key, strlen(c->info.key))), c->words_hash);
    }
    return waiting;
}

// ---- while the game runs
void cheats_frame(uint64_t frame) {
    enum { FIRST = 60 };   // by then the game has asked for the pad, which starts the input
    uint64_t held = 0;
    int32_t stick[4];
    if (!each_frame || frame < FIRST) return;
    input_poll(&held, &stick[0], &stick[1], &stick[2], &stick[3]);   // nothing is held while the menu is open
    for (Cheat *c = cheats; c < cheats + cheats_n; c++) {
        int on = __atomic_load_n(&c->on, __ATOMIC_RELAXED);
        if (c->info.kind == CHEAT_KEY && c->set >= 0) {
            on = on && (held & c->info.buttons) == c->info.buttons;
            if (rt_patch_enabled(c->set) != on) rt_patch_switch(c->set, on);
        } else if ((c->info.kind == CHEAT_DATA && on) || (c->info.kind == CHEAT_MASTER && c->set < 0)) {
            cheat_vm_run(c->words, c->n, held);
        }
    }
}

int cheats_count(void) { return cheats_n; }
const char *cheats_file(void) { return file_name; }
const CheatInfo *cheats_info(int i) { return i >= 0 && i < cheats_n ? &cheats[i].info : NULL; }
int cheats_on(int i) { return i >= 0 && i < cheats_n && __atomic_load_n(&cheats[i].on, __ATOMIC_RELAXED); }

void cheats_set(int i, int on) {
    const CheatInfo *info = cheats_info(i);
    if (!info || (info->kind != CHEAT_CODE && info->kind != CHEAT_KEY && info->kind != CHEAT_DATA)) return;
    __atomic_store_n(&cheats[i].on, on != 0, __ATOMIC_RELAXED);
    if (info->kind == CHEAT_CODE) rt_patch_switch(cheats[i].set, on != 0);
    cfg_set(info->key, on ? "1" : "0");
    rt_log("cheats: %s/%s %s", info->mod, info->name, on ? "on" : "off");
}

const char *cheats_buttons(uint32_t mask, char *buf, int n) {
    static const char *const names[] = {   // by HidNpadButton bit
        "A", "B", "X", "Y", "Left stick press", "Right stick press", "L", "R", "ZL", "ZR", "+", "-", "D-pad left", "D-pad up",
        "D-pad right", "D-pad down", "Left stick left", "Left stick up", "Left stick right", "Left stick down",
        "Right stick left", "Right stick up", "Right stick right", "Right stick down"};
    int len = 0;
    buf[0] = 0;
    for (size_t b = 0; b < sizeof names / sizeof *names && len < n; b++)
        if (mask >> b & 1) len += snprintf(buf + len, (size_t)(n - len), "%s%s", len ? " + " : "", names[b]);
    return buf;
}
