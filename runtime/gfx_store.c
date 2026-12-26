#include "gfx_store.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "platform/platform.h"

typedef struct { uint8_t name[32]; uint32_t kind, size; uint64_t at; } Entry;
typedef struct { char magic[8]; uint32_t count, zero; } Head;
_Static_assert(sizeof(Entry) == 48 && sizeof(Head) == 16, "as in the file");
enum { ROOM = PLAT_PATH_MAX + 96 };     // of a path in the folder

static const char *const ending[] = {"", ".spv", ".res.json", ".use", ".in"};
static char folder[PLAT_PATH_MAX];
static PlatFile *pack;
static Entry *entry;                    // read once, and never changed
static uint32_t n_entries;

const char *gfxst_dir(void) { return folder; }

void gfxst_hex(const uint8_t name[32], char out[65]) {
    for (int i = 0; i < 64; i++) out[i] = "0123456789abcdef"[name[i / 2] >> (i & 1 ? 0 : 4) & 15];
    out[64] = 0;
}

int gfxst_unhex(const char *hex, uint8_t name[32]) {
    memset(name, 0, 32);
    for (int i = 0; i < 64; i++) {
        char c = hex[i];
        int v = c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1;
        if (v < 0) return 0;
        name[i / 2] = (uint8_t)(name[i / 2] << 4 | v);
    }
    return 1;
}

static int below(const Entry *e, uint32_t kind, const uint8_t name[32]) {
    return e->kind != kind ? e->kind < kind : memcmp(e->name, name, 32) < 0;
}
static uint32_t first_from(uint32_t kind, const uint8_t name[32]) {       // the first entry that is not below this
    uint32_t from = 0;
    for (uint32_t n = n_entries; n; n /= 2) {
        uint32_t half = n / 2;
        if (below(&entry[from + half], kind, name)) from += half + 1, n -= 1;    // n - half - 1 are left, which is n / 2 of n - 1
    }
    return from;
}
static const Entry *find(uint32_t kind, const uint8_t name[32]) {
    uint32_t i = first_from(kind, name);
    return i < n_entries && entry[i].kind == kind && !memcmp(entry[i].name, name, 32) ? &entry[i] : NULL;
}

static int read_at(uint64_t at, void *to, uint32_t n) { return plat_file_pread(pack, to, n, at) == n; }

// Why the pack is of no use, or NULL.
static const char *read_index(uint32_t *n) {
    PlatFileId id;
    Head h;
    if (!plat_file_id(pack, &id) || !read_at(0, &h, sizeof h) || memcmp(h.magic, "TKSPACK1", 8)) return "it does not begin like one";
    if (h.count > 1u << 24 || sizeof h + h.count * sizeof *entry > id.size) return "its list is cut off";
    if (!(entry = malloc(h.count * sizeof *entry + 1))) return "there is no memory for its list";
    if (!read_at(sizeof h, entry, h.count * (uint32_t)sizeof *entry)) return "its list cannot be read";
    for (uint32_t i = 0; i < h.count; i++) {
        if (entry[i].at > id.size || entry[i].size > id.size - entry[i].at) return "it is cut off";
        if (i && !below(&entry[i - 1], entry[i].kind, entry[i].name)) return "its list is out of order";
    }
    *n = h.count;
    return NULL;
}

void gfxst_open(const char *dir) {
    char path[ROOM];
    snprintf(folder, sizeof folder, "%s", dir);
    snprintf(path, sizeof path, "%s/shader-cache.pack", folder);
    if (!folder[0] || !(pack = plat_file_open(path))) return;
    const char *bad = read_index(&n_entries);
    if (!bad) {
        rt_log("gfx_store: %u files in %s", n_entries, path);
        return;
    }
    rt_log("gfx_store: %s is not used, as %s", path, bad);
    plat_file_close(pack), pack = NULL;
    free(entry), entry = NULL;
}

void gfxst_path(int kind, const uint8_t name[32], char *out, size_t cap) {
    char hex[65];
    gfxst_hex(name, hex);
    snprintf(out, cap, "%s/%s%s%s", folder, kind == GFXST_INPUTS ? "in/" : "", hex, ending[kind]);
}

uint8_t *gfxst_read(int kind, const uint8_t name[32], int where, uint64_t *size) {
    const Entry *e = where & GFXST_PACKED ? find((uint32_t)kind, name) : NULL;
    if (e && e->size) {
        uint8_t *data = malloc((size_t)e->size + 1);
        if (data && read_at(e->at, data, e->size)) return data[e->size] = 0, *size = e->size, data;
        free(data);
    }
    if (!(where & GFXST_LOOSE) || !folder[0]) return NULL;
    char path[ROOM];
    gfxst_path(kind, name, path, sizeof path);
    return plat_file_read(path, size);
}

int gfxst_has(int kind, const uint8_t name[32]) {
    char path[ROOM];
    if (find((uint32_t)kind, name)) return 1;
    gfxst_path(kind, name, path, sizeof path);
    return folder[0] && plat_file_exists(path);
}

int gfxst_write(int kind, const uint8_t name[32], const void *data, size_t size) {
    char path[ROOM];
    if (!folder[0]) return 0;
    gfxst_path(kind, name, path, sizeof path);
    if (plat_file_write_atomic(path, data, size)) return 1;
    *plat_last_sep(path) = 0, plat_file_mkdir_p(path);      // the first of its folder
    gfxst_path(kind, name, path, sizeof path);
    return plat_file_write_atomic(path, data, size);
}

// ---- all of a kind

typedef struct { uint8_t (*v)[32]; size_t n, room; uint32_t kind; } Names;

static int add_name(const char *file, void *ctx) {
    Names *a = ctx;
    uint8_t name[32];
    if (!gfxst_unhex(file, name) || strcmp(file + 64, ending[a->kind])) return 1;       // not one of ours
    if (a->n == a->room) {
        uint8_t (*more)[32] = realloc(a->v, (a->room = 2 * a->room + 64) * 32);
        if (!more) return 0;
        a->v = more;
    }
    memcpy(a->v[a->n++], name, 32);
    return 1;
}
static Names loose_names(int kind) {
    char path[ROOM];
    Names a = {.kind = (uint32_t)kind};
    snprintf(path, sizeof path, "%s%s", folder, kind == GFXST_INPUTS ? "/in" : "");
    if (folder[0]) plat_file_list(path, ending[kind], add_name, &a);
    return a;
}

static const uint8_t lowest[32];
uint8_t (*gfxst_names(int kind, size_t *n))[32] {
    uint32_t from = first_from((uint32_t)kind, lowest), to = first_from((uint32_t)kind + 1, lowest);
    Names a = loose_names(kind);
    uint8_t (*all)[32] = malloc((to - from + a.n + 1) * 32);
    *n = 0;
    for (uint32_t i = from; all && i < to; i++) memcpy(all[(*n)++], entry[i].name, 32);
    for (size_t i = 0; all && i < a.n; i++)
        if (!find((uint32_t)kind, a.v[i])) memcpy(all[(*n)++], a.v[i], 32);
    free(a.v);
    return all;
}

void gfxst_read_all(int kind, void (*cb)(const uint8_t name[32], const uint8_t *data, uint64_t size, void *ctx), void *ctx) {
    enum { AT_ONCE = 1 << 16 };         // the packer lays files of a kind side by side: read as many as fit in this
    uint8_t *many = malloc(AT_ONCE), *data;
    uint32_t i = first_from((uint32_t)kind, lowest), to = first_from((uint32_t)kind + 1, lowest);
    uint64_t size;
    while (i < to) {
        uint32_t end = i, bytes = 0;
        while (end < to && entry[end].at == entry[i].at + bytes && entry[end].size <= AT_ONCE - bytes) bytes += entry[end++].size;
        if (many && end > i + 1 && read_at(entry[i].at, many, bytes)) {
            for (uint32_t k = i; k < end; k++) cb(entry[k].name, many + (entry[k].at - entry[i].at), entry[k].size, ctx);
        } else {                        // one by one: a bad place on the disk costs only the files that lie there
            end += end == i; for (; i < end; i++)
                if ((data = gfxst_read(kind, entry[i].name, GFXST_PACKED, &size))) cb(entry[i].name, data, size, ctx), free(data);
        }
        i = end;
    }
    free(many);
    Names a = loose_names(kind);
    for (size_t k = 0; k < a.n; k++)
        if ((data = gfxst_read(kind, a.v[k], GFXST_LOOSE, &size))) cb(a.v[k], data, size, ctx), free(data);
    free(a.v);
}
