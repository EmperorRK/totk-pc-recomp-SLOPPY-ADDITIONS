// The code that mods bring. The game's own code was compiled by the setup, so a mod's code must be compiled in with it:
// ExeFS patch files (.ips, .pchtxt; tools/exefs_patches.py) and exefs/subsdk* plugins (tools/exefs_plugins.py). Each file
// becomes a patch set mod_<hash of its path>, on or off with its mod. What the setup made of a file is a line in
//   build-cache/exefs.status, plugins.status   path hash, content hash, kind, the port's own sets it replaces ("-" none), note
//   build-cache/exefs.data                     path hash, content hash, place in main, bytes [, "base" or "text"]
//   build-cache/plugins.stale                  path hash, content hash, why the plugin did not start as the build expected
// with tabs between, all numbers in hex. A file without its line is newer than the build, and its mod stays off until the
// setup has built it in (mods_rebuild.c). A replaced exefs/main is another game's code, which no build can take in.
//
// Patch files also write into main's data. A console's loader does that before the game's first instruction, and so does
// this: exefs.data has the bytes, and mods_exefs_switch stores them once main is loaded.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "fnv.h"
#include "host.h"
#include "image_write.h"
#include "mods_list.h"
#include "platform/platform.h"

#define HEX "0123456789abcdefABCDEF"
#define LEN(a) ((int)(sizeof(a) / sizeof *(a)))

// ---- the files in build-cache
typedef struct { const char *name; char *text; int pretended; } Listing;   // read once; or a probe's text instead
static Listing patch_list = {.name = "build-cache/exefs.status"}, data_list = {.name = "build-cache/exefs.data"},
               plugin_list = {.name = "build-cache/plugins.status"}, stale_list = {.name = "build-cache/plugins.stale"};

static const char *listing(Listing *l) {
    char path[PLAT_PATH_MAX];
    uint64_t n;
    if (!l->text && mods_beside_exe(path, sizeof path, l->name)) l->text = (char *)plat_file_read(path, &n);
    if (!l->text) l->text = calloc(1, 1);
    return l->text ? l->text : "";
}

typedef struct { uint32_t path, content; } FileId;

// What the line of a file says behind its two hashes, and its length; NULL without such a line
static const char *line_of(Listing *l, FileId id, int *len) {
    char start[24];
    size_t n = (size_t)snprintf(start, sizeof start, "%08X\t%08X\t", id.path, id.content);
    for (const char *line = listing(l); line; line = (line = strchr(line, '\n')) ? line + 1 : NULL) {
        if (strncmp(line, start, n)) continue;
        *len = (int)strcspn(line + n, "\r\n");
        return *len ? line + n : NULL;
    }
    return NULL;
}

typedef struct { char kind[16], replaces[256], note[256]; } Built;

static int built(Listing *l, FileId id, Built *b) {
    char copy[600];
    int len;
    const char *line = line_of(l, id, &len);
    snprintf(copy, sizeof copy, "%.*s", line ? len : 0, line ? line : "");
    char *replaces = strchr(copy, '\t'), *note = replaces ? strchr(replaces + 1, '\t') : NULL;
    if (!note) return 0;
    *replaces++ = 0, *note++ = 0;
    snprintf(b->kind, sizeof b->kind, "%s", copy);
    snprintf(b->replaces, sizeof b->replaces, "%s", strcmp(replaces, "-") ? replaces : "");
    snprintf(b->note, sizeof b->note, "%s", note);
    return 1;
}

// ---- which game
const char *mods_main_build_id(void) {
    static char id[65];
    static int asked;
    char path[PLAT_PATH_MAX];
    uint8_t head[0x60];
    if (asked) return id;
    asked = 1;
    snprintf(path, sizeof path, "%s/main", rt_config()->exefs);
    PlatFile *f = plat_file_open(path);
    if (!f) return id;
    if (plat_file_pread(f, head, sizeof head, 0) == sizeof head && !memcmp(head, "NSO0", 4))
        for (int i = 0; i < 32; i++) sprintf(id + 2 * i, "%02x", head[0x40 + i]);
    plat_file_close(f);
    return id;
}

// Patch files name a build in hex, often without the zeros at its end. When main cannot be read, any name will do.
static int names_this_build(const char *hex, size_t n) {
    const char *id = mods_main_build_id();
    if (!*id) return 1;
    return n > 0 && n <= 64 && !strncasecmp(hex, id, n) && strspn(id + n, "0") == 64 - n;
}

static int for_this_build(const char *leaf, const char *text, uint64_t n) {
    if (mods_ends(leaf, ".ips")) return names_this_build(leaf, strlen(leaf) - 4);
    for (const char *line = text, *end = text + n; line; line = memchr(line, '\n', (size_t)(end - line))) {
        line += line != text;
        if (end - line > 8 && !memcmp(line, "@nsobid-", 8)) return names_this_build(line + 8, strspn(line + 8, HEX));
    }
    return 0;
}

// ---- a mod's files
typedef struct { ModInfo *m; const char *folder, *inside; } Walk;   // the folder read, and its path inside the mod

// A comma before every one but the first
static void join(char *list, size_t cap, const char *between, const char *what) {
    size_t n = strlen(list);
    if (*what) snprintf(list + n, cap - n, "%s%s", n ? between : "", what);
}

static void cannot_run(ModInfo *m, const char *leaf) { join(m->code, sizeof m->code, ", ", leaf); }

// The file's text and its two hashes, as the setup's tools make them; NULL when it cannot be read
static char *read_file(const Walk *w, const char *leaf, uint64_t *n, FileId *id) {
    char path[4300], inside[600];
    snprintf(path, sizeof path, "%s/%s", w->folder, leaf);
    snprintf(inside, sizeof inside, "%s/%s/%s", w->m->name, w->inside, leaf);
    char *text = (char *)plat_file_read(path, n);
    if (text) *id = (FileId){fnv(inside, strlen(inside)), fnv(text, (size_t)*n)};
    else rt_log("mods: %s: cannot read %s", w->m->name, path);
    return text;
}

static void wait_for_build(ModInfo *m, FileId id) {
    char hex[9];
    m->pending++;
    snprintf(hex, sizeof hex, "%08X", id.path);
    m->pending_key = fnv_mix(m->pending_key, fnv(hex, 8));
    snprintf(hex, sizeof hex, "%08X", id.content);
    m->pending_key = fnv_mix(m->pending_key, fnv(hex, 8));
}

static void take_plugin(const Walk *w, const char *leaf) {
    ModInfo *m = w->m;
    uint64_t n;
    int len;
    FileId id;
    Built b;
    char *text = read_file(w, leaf, &n, &id);
    free(text);
    if (!text) {
        cannot_run(m, leaf);
        return;
    }
    if (!built(&plugin_list, id, &b) || line_of(&stale_list, id, &len)) {
        wait_for_build(m, id);
        return;
    }
    if (!strcmp(b.kind, "plugin") && m->nsets < LEN(m->sets) && m->nplugins < LEN(m->plugin_keys)) {
        m->sets[m->nsets++] = id.path;
        m->plugin_keys[m->nplugins] = id.path;
        m->plugin_contents[m->nplugins++] = id.content;
        const char *hooks = strstr(b.note, ", ");   // "plugin0, 103 hooks"
        if (hooks) m->plugin_hooks += atoi(hooks + 2);
        join(m->overrides, sizeof m->overrides, ",", b.replaces);
    } else {
        cannot_run(m, leaf);
        if (!m->plugin_note[0]) snprintf(m->plugin_note, sizeof m->plugin_note, "%s", b.note);
    }
    if (!m->plugin_file[0]) snprintf(m->plugin_file, sizeof m->plugin_file, "%s", leaf);
}

// main.npdm by itself is no code: it describes the process
static int module_file(const char *leaf, int kind, uint64_t size, void *ctx) {
    const Walk *w = ctx;
    int plugin = !strncasecmp(leaf, "subsdk", 6);
    (void)size;
    if (kind != PLAT_FS_FILE || (!plugin && strcasecmp(leaf, "main"))) return 1;
    w->m->kind |= MOD_SUBSDK;
    if (plugin) take_plugin(w, leaf);
    else cannot_run(w->m, leaf);
    return 1;
}

static int patch_file(const char *leaf, int kind, uint64_t size, void *ctx) {
    const Walk *w = ctx;
    ModInfo *m = w->m;
    uint64_t n;
    unsigned long data;
    FileId id;
    Built b;
    (void)size;
    if (kind != PLAT_FS_FILE || (!mods_ends(leaf, ".ips") && !mods_ends(leaf, ".pchtxt"))) return 1;
    m->kind |= MOD_EXEFS;
    char *text = read_file(w, leaf, &n, &id);
    if (!text) return 1;
    int ours = for_this_build(leaf, text, n);
    free(text);
    if (!ours) {
        m->other_version++;
    } else if (!built(&patch_list, id, &b)) {
        wait_for_build(m, id);
    } else if (!strcmp(b.kind, "unsupported")) {
        if (!m->unsupported++) snprintf(m->note, sizeof m->note, "%s: %s", leaf, b.note);
    } else if (!strcmp(b.kind, "other")) {
        m->other_version++;
    } else {
        int code = !strcmp(b.kind, "code");
        if (!code && strcmp(b.kind, "data")) return 1;
        if (code && m->nsets < LEN(m->sets)) {
            m->sets[m->nsets++] = id.path;
            join(m->overrides, sizeof m->overrides, ",", b.replaces);
        }
        if (!code && m->ndata < LEN(m->data)) m->data[m->ndata++] = id.path;
        if (sscanf(b.note, "data %lu", &data) == 1) m->data_bytes += (uint32_t)data;
    }
    return 1;
}

static int patch_folder(const char *leaf, int kind, uint64_t size, void *ctx) {
    const Walk *above = ctx;
    char path[4300], inside[600];
    (void)size;
    if (kind != PLAT_FS_DIR) return 1;
    snprintf(path, sizeof path, "%s/%s", above->folder, leaf);
    snprintf(inside, sizeof inside, "%s/%s", above->inside, leaf);
    plat_fs_list(path, patch_file, &(Walk){above->m, path, inside});
    return 1;
}

void mods_read_code(ModInfo *m, const char *folder) {
    static const char atmosphere[] = "atmosphere/exefs_patches";
    char patches[2200];
    Walk exefs = {m, m->exefs, m->exefs + strlen(folder) + 1};
    if (m->exefs[0]) {
        plat_fs_list(m->exefs, module_file, &exefs);
        plat_fs_list(m->exefs, patch_file, &exefs);
    }
    snprintf(patches, sizeof patches, "%s/%s", folder, atmosphere);
    if (*folder && plat_dir_exists(patches)) plat_fs_list(patches, patch_folder, &(Walk){m, patches, atmosphere});
}

int mods_exefs_pending(uint32_t *key) {
    uint32_t n = 0;
    for (const ModInfo *m = mod_list.at; m < mod_list.at + mod_list.n; m++) {
        if (!m->start_enabled || m->problem != MOD_EXEFS_LATER) continue;
        n += m->pending;
        *key = fnv_mix(*key, m->pending_key);
    }
    return (int)n;
}

// ---- main's data
// A run of bytes. ADD_BASE is a word that the console's dynamic linker would have added main's address to. IN_GAP may lie
// between the game's functions, where only zeros are: new code reads its constants there (exefs_patches.py new_code).
typedef enum { BYTES, ADD_BASE, IN_GAP, UNREADABLE } RunKind;
typedef struct { FileId id; uint64_t at; const uint8_t *bytes; int n; RunKind kind; const char *line; int len; } Run;
static struct { Run *at; uint8_t *bytes; int n, read; } runs;   // all of exefs.data, in its order

static int from_hex(const char *s, size_t n, uint64_t *v) {
    char digits[20], *end;
    if (!n || n > 16 || strspn(s, HEX) < n) return 0;
    memcpy(digits, s, n);
    digits[n] = 0;
    *v = strtoull(digits, &end, 16);
    return 1;
}

// Reads a line of exefs.data; its bytes go to out, how many follows from the line
static Run read_run(const char *line, int len, uint8_t *out) {
    enum { PATH, CONTENT, PLACE, DATA, KIND, FIELDS };
    struct { const char *at; size_t n; } f[FIELDS] = {{0}};
    Run r = {.kind = UNREADABLE, .bytes = out, .line = line, .len = len};
    uint64_t path, content, byte;
    int fields = 0;
    for (const char *p = line, *end = line + len; p <= end && fields < FIELDS; p += f[fields++].n + 1)
        f[fields].at = p, f[fields].n = strcspn(p, "\t\r\n");
    if (!fields || !from_hex(line, f[PATH].n < 8 ? f[PATH].n : 8, &path)) return r;
    r.id.path = (uint32_t)path;   // so that its mod hears of it, whatever is wrong with the rest
    if (fields < KIND || f[PATH].n != 8 || f[CONTENT].n != 8 || !from_hex(f[CONTENT].at, 8, &content) ||
        !from_hex(f[PLACE].at, f[PLACE].n, &r.at) || !f[DATA].n || f[DATA].n % 2 || f[DATA].n > 512)
        return r;
    r.id.content = (uint32_t)content;
    for (size_t i = 0; i < f[DATA].n; i += 2, r.n++) {
        if (!from_hex(f[DATA].at + i, 2, &byte)) return r;
        *out++ = (uint8_t)byte;
    }
    if (fields == KIND) r.kind = BYTES;
    else if (f[KIND].n == 4 && !strncmp(f[KIND].at, "text", 4)) r.kind = IN_GAP;
    else if (f[KIND].n == 4 && !strncmp(f[KIND].at, "base", 4) && r.n == 8) r.kind = ADD_BASE;
    return r;
}

static void runs_read(void) {
    if (runs.read) return;
    const char *text = listing(&data_list);
    int lines = 1;
    size_t used = 0;
    runs.read = 1;
    for (const char *p = text; (p = strchr(p, '\n')); p++) lines++;
    runs.at = calloc((size_t)lines, sizeof *runs.at);
    runs.bytes = malloc(strlen(text) / 2 + 1);
    if (!runs.at || !runs.bytes) rt_fatal("mods: out of memory");
    for (const char *line = text; *line; line += *line == '\n') {
        int len = (int)strcspn(line, "\r\n");
        if (len && *line != '#') {
            runs.at[runs.n] = read_run(line, len, runs.bytes + used);
            used += (size_t)runs.at[runs.n++].n;
        }
        line += strcspn(line, "\n");
    }
}

static void runs_forget(void) {
    free(runs.at), free(runs.bytes);
    memset(&runs, 0, sizeof runs);
}

typedef struct {   // where main lies, and how to write there; near is for the port's own way of writing
    uint64_t base, size, code_end;
    int (*store)(uint64_t addr, const uint8_t *bytes, int n);
    ImageStretch near;
} Image;

static int has_file(const ModInfo *m, uint32_t path) {
    for (int i = 0; i < m->nsets; i++) if (m->sets[i] == path) return 1;
    for (int i = 0; i < m->ndata; i++) if (m->data[i] == path) return 1;
    return 0;
}

static int all_zero(Image *im, uint64_t at, int n) {
    const uint8_t *p = (const uint8_t *)(uintptr_t)at;
    for (uint64_t page = at & ~0xFFFull; page < at + (uint64_t)n; page += 0x1000) {
        int prot = image_prot(&im->near, page, im->base + im->size);
        if (prot != PLAT_PROT_READ && prot != PLAT_PROT_RW) return 0;
    }
    while (n && !*p) n--, p++;
    return !n;
}

// Whether the run is of a file as it was built in, and lies where it may
static int run_fits(Image *im, const Run *r) {
    Built b;
    if (r->kind == UNREADABLE || !built(&patch_list, r->id, &b) || (strcmp(b.kind, "code") && strcmp(b.kind, "data"))) return 0;
    if (r->at > im->size || (uint64_t)r->n > im->size - r->at) return 0;
    return r->kind == IN_GAP ? all_zero(im, im->base + r->at, r->n) : r->at >= im->code_end;
}

// Whether an earlier run of the same mod already goes into the gap: two files whose new code was put into one place
static int gap_taken(const ModInfo *m, const Run *r) {
    if (r->kind != IN_GAP) return 0;
    for (const Run *p = runs.at; p < r; p++)
        if (p->kind == IN_GAP && p->at < r->at + (uint64_t)r->n && r->at < p->at + (uint64_t)p->n && has_file(m, p->id.path))
            return 1;
    return 0;
}

// The bytes that several mods store
typedef struct { uint64_t from, to; int place; } Span;   // place: of the mod in the list
static struct { Span *at; int n, cap; } spans;

static void span_add(uint64_t from, int n, int place) {
    if (spans.n == spans.cap) {
        int cap = spans.cap ? 2 * spans.cap : 512;
        Span *more = realloc(spans.at, (size_t)cap * sizeof *more);
        if (!more) return;   // stored all the same; a conflict there goes unseen
        spans.at = more, spans.cap = cap;
    }
    spans.at[spans.n++] = (Span){from, from + (uint64_t)n, place};
}

static int by_from(const void *a, const void *b) {
    uint64_t x = ((const Span *)a)->from, y = ((const Span *)b)->from;
    return (x > y) - (x < y);
}

static void data_conflicts(void) {
    int found = 0;
    qsort(spans.at, (size_t)spans.n, sizeof *spans.at, by_from);
    for (const Span *a = spans.at, *end = a + spans.n; a < end; a++)
        for (const Span *b = a + 1; b < end && b->from < a->to; b++) {
            if (a->place == b->place) continue;
            const Span *top = a->place < b->place ? a : b, *under = top == a ? b : a;
            uint64_t to = a->to < b->to ? a->to : b->to;
            mods_conflict(mod_list.at[top->place].id, mod_list.at[under->place].id, MOD_PART_DATA, (uint32_t)(to - b->from));
            found = 1;
        }
    free(spans.at);
    memset(&spans, 0, sizeof spans);
    if (found) mods_conflicts_log(MOD_PART_DATA);
}

// All of m's data or, when anything is wrong with it, none: half a patch does more harm than no patch. place is the mod's
// in the list, -1 to leave its bytes out of the conflicts. The bytes stored, -1 for none.
static long put_data(Image *im, const ModInfo *m, int place) {
    long total = 0;
    runs_read();
    for (const Run *r = runs.at; r < runs.at + runs.n; r++) {
        if (!has_file(m, r->id.path)) continue;
        if (!run_fits(im, r) || gap_taken(m, r)) {
            rt_log("mods: %s: a line of build-cache/exefs.data does not fit this build: %.*s", m->name, r->len, r->line);
            return -1;
        }
        total += r->n;
    }
    if (total != (long)m->data_bytes) {   // the file is cut off, or from another build
        rt_log("mods: %s: build-cache/exefs.data holds %ld of the %u bytes its ExeFS patch files write", m->name, total,
               m->data_bytes);
        return -1;
    }
    for (const Run *r = runs.at; total && r < runs.at + runs.n; r++) {
        if (!has_file(m, r->id.path)) continue;
        uint64_t at = im->base + r->at, word;
        const uint8_t *bytes = r->bytes;
        if (r->kind == ADD_BASE) {
            memcpy(&word, bytes, sizeof word);
            word += im->base;
            bytes = (const uint8_t *)&word;
        }
        if (!(im->store ? im->store(at, bytes, r->n) : image_write(&im->near, im->base + im->size, at, bytes, (uint64_t)r->n))) {
            rt_log("mods: %s: cannot write main+%#llx", m->name, (unsigned long long)r->at);
            return -1;
        }
        if (place >= 0) span_add(at, r->n, place);
    }
    return total;
}

long mods_exefs_data(const ModInfo *m, uint64_t base, uint64_t size, uint64_t code_end,
                     int (*store)(uint64_t addr, const uint8_t *bytes, int n)) {
    return put_data(&(Image){base, size, code_end, store, {0}}, m, -1);
}

// ---- main's code
static int in_use(const ModInfo *m) { return m->start_enabled && m->problem == MOD_OK; }

// The mod whose patch set this is, when it is in use
static const ModInfo *mod_of(int set) {
    const char *name = rt_patch_name(set);
    if (!name || strncmp(name, "mod_", 4)) return NULL;
    uint32_t path = (uint32_t)strtoul(name + 4, NULL, 16);
    for (const ModInfo *m = mod_list.at; m < mod_list.at + mod_list.n; m++)
        for (int k = 0; in_use(m) && k < m->nsets; k++)
            if (m->sets[k] == path) return m;
    return NULL;
}

// Where several mods patch one place in the code, the highest of them has it (patches.c rt_patch_picks). Tells the log
// and the conflict table. Two files of one mod are no conflict: the later one has it, as it does on the console.
static void code_conflicts(void) {
    enum { SHOWN = 32 };
    int found = 0;
    for (int i = 0; i < rt_patch_pick_count(); i++) {
        const RtPatchPick *pick = rt_patch_pick_at(i);
        int winner = rt_patch_pick_winner(i);
        const ModInfo *top = winner < 0 ? NULL : mod_of(pick->sets[winner]);
        char lost[512] = "";
        for (int k = 0; top && k < pick->nsets; k++) {
            const ModInfo *under = rt_patch_enabled(pick->sets[k]) ? mod_of(pick->sets[k]) : NULL;
            int counted = !under || under == top;
            for (int j = 0; j < k && !counted; j++) counted = rt_patch_enabled(pick->sets[j]) && mod_of(pick->sets[j]) == under;
            if (counted) continue;
            mods_conflict(top->id, under->id, MOD_PART_CODE, 1);
            join(lost, sizeof lost, ", ", under->name);
        }
        if (*lost && ++found <= SHOWN)
            rt_log("mods: code site %s+%#x: %s's patch runs; %s's stays off (higher in the list wins)", pick->module,
                   pick->offset, top->name, lost);
    }
    if (found > SHOWN) rt_log("mods: %d more contested code sites", found - SHOWN);
    if (found) mods_conflicts_log(MOD_PART_CODE);
}

// ---- The built-in Descend (recomp/descend; tools/exefs_patches.py Output.descend): the patch set `descend`, which the
// QOL tab switches (runtime/ui/menu.cpp qol_apply), and data lines under the file hash DESCEND_KEY: Ultimate Ascend's
// words in main's zero gaps, its new code and the constants that code reads. They are stored whether the setting is on
// or not: only the set's own code reads those gaps, so the game runs as before with the set off, and switching it on in
// play needs nothing more (the mod starts itself at its first hook, its input poll). The set stays off for good when
// the data cannot all be stored, or while an enabled mod patches its sites (Ultimate Ascend installed as a mod: its own
// copy runs).
#define DESCEND_KEY 0x3FD9F805u   // FNV-1a 32 of "descend"
static int descend_state;        // 0 not built, 1 usable, 2 data not stored, 3 replaced by a mod
static char descend_by[sizeof mod_list.at[0].name];   // state 3: the enabled mod that replaces it, for the QOL row

static void descend_apply(Image *im) {
    descend_state = 0;
    descend_by[0] = 0;
    int set = rt_patch_set("descend");
    if (set < 0) return;
    // An enabled mod that patches its sites (Ultimate Ascend installed as a mod) runs its own copy: its text lines go
    // over the same zero gaps, which must still be zeros for them (mods_exefs_data), so the built-in stores nothing.
    for (const ModInfo *m = mod_list.at; m < mod_list.at + mod_list.n; m++) {
        if (!in_use(m)) continue;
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
    ModInfo d = {.name = "Descend (built in)", .nsets = 1, .sets = {DESCEND_KEY}};
    char start[12];
    unsigned long bytes = 0;
    Built b;
    snprintf(start, sizeof start, "%08X\t", DESCEND_KEY);
    const char *line = listing(&patch_list);
    while (line && strncmp(line, start, 9)) line = (line = strchr(line, '\n')) ? line + 1 : NULL;
    int known = line && built(&patch_list, (FileId){DESCEND_KEY, (uint32_t)strtoul(line + 9, NULL, 16)}, &b) &&
                !strcmp(b.kind, "code") && sscanf(b.note, "data %lu", &bytes) == 1;
    d.data_bytes = (uint32_t)bytes;
    long stored = known && im->size ? put_data(im, &d, -1) : -1;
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

// ---- the start of the game
void mods_exefs_apply(uint64_t base, uint64_t size, uint64_t code_end,
                      int (*store)(uint64_t addr, const uint8_t *bytes, int n)) {
    Image im = {base, size, code_end, store, {0}};
    descend_apply(&im);   // the lowest layer
    // From the bottom of the list up, so that where two mods store the same byte the higher one's stays, as with files
    for (int place = mod_list.n - 1; place >= 0; place--) {
        const ModInfo *m = &mod_list.at[place];
        char replaces[sizeof m->overrides], name[16], *rest;
        if (!in_use(m) || (!m->nsets && !m->ndata)) continue;
        long stored = size ? put_data(&im, m, place) : 0;
        if (stored < 0) {
            rt_log("mods: %s: its ExeFS patch files stay off: their data writes could not all be stored", m->name);
            continue;
        }
        for (int k = 0; k < m->nsets; k++) {
            snprintf(name, sizeof name, "mod_%08x", m->sets[k]);
            int set = rt_patch_set(name);
            if (set < 0) {
                rt_log("mods: %s: patch set %s is not in this build", m->name, name);
                continue;
            }
            rt_patch_rank(set, place);
            rt_patch_switch(set, 1);
        }
        snprintf(replaces, sizeof replaces, "%s", m->overrides);
        for (char *own = strtok_r(replaces, ",", &rest); own; own = strtok_r(NULL, ",", &rest)) {
            int set = rt_patch_set(own);
            if (set >= 0) rt_patch_switch(set, 0);
            if (!strcmp(own, "descend") && descend_state == 1) {   // so that the menu's switch leaves it off too
                descend_state = 3;
                snprintf(descend_by, sizeof descend_by, "%s", m->name);
            }
            rt_log("mods: %s replaces the port's patch set %s; it stays off", m->name, own);
        }
        rt_log("mods: %s: %d ExeFS patch files on, %ld bytes of main's data stored", m->name, m->nsets + m->ndata, stored);
    }
    data_conflicts();
    rt_patch_picks();
    code_conflicts();
}

void mods_exefs_switch(void) {
    const RtLoaded *game = NULL;
    mods_scan();
    for (int i = 0; i < ldr_count(); i++) if (!strcmp(ldr_module(i)->name, "main")) game = ldr_module(i);
    if (game) mods_exefs_apply(game->base, game->size, game->text_end, NULL);
    else mods_exefs_apply(0, 0, 0, NULL);
}

// ---- a plugin that did not start as the build expected
// Adds a line to plugins.stale: the setup builds that plugin again (installer/core/buildparts.py Translate)
static void stale_add(const char *line) {
    const char *had = listing(&stale_list);
    size_t n = strlen(had) + strlen(line) + 1;
    char path[PLAT_PATH_MAX], *text = malloc(n);
    if (text) {
        snprintf(text, n, "%s%s", had, line);
        free(stale_list.text);
        stale_list.text = text;
    }
    if (stale_list.pretended || !mods_beside_exe(path, sizeof path, stale_list.name)) return;
    FILE *f = fopen(path, "ab");
    if (!f || fputs(line, f) < 0) rt_log("mods: cannot write %s", path);
    if (f) fclose(f);
}

void mods_plugin_off(int set, const char *why) {
    char line[400];
    rt_patch_switch(set, 0);
    const ModInfo *found = mod_of(set);
    if (!found) return;
    ModInfo *m = &mod_list.at[found - mod_list.at];
    uint32_t path = (uint32_t)strtoul(rt_patch_name(set) + 4, NULL, 16);
    snprintf(m->plugin_off, sizeof m->plugin_off, "%s", why);
    for (int k = 0; k < m->nplugins; k++) {
        if (m->plugin_keys[k] != path) continue;
        snprintf(line, sizeof line, "%08X\t%08X\t%s\n", path, m->plugin_contents[k], why);
        stale_add(line);
    }
    rt_log("mods: %s: its plugin stays off this run (%s); it waits for the rebuild at the next start", m->name, why);
    mods_conflicts_forget(MOD_PART_CODE);   // others may have its places in the code now
    code_conflicts();
}

// ---- --probe-mods
static void pretend(Listing *l, const char *text) {
    free(l->text);
    l->text = text ? strdup(text) : NULL;
    l->pretended = text != NULL;
}

void mods_probe_cache(const char *status, const char *data) {
    pretend(&patch_list, status);
    pretend(&data_list, data);
    runs_forget();
}

void mods_probe_plugins(const char *status, const char *stale) {
    pretend(&plugin_list, status);
    pretend(&stale_list, stale);
    stale_list.pretended = status != NULL;
}
