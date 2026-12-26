// The resource size table a start with mods serves (restbl.h says what the table is): the game's own, with what the mods'
// tables ask for, the entry each of the mods' files needs by its size, the same for the members of their packs, and the
// room learned from earlier crashes. The game's entries never get smaller. It is written to <profile>/mods/.
//
// Building it opens every mod file and unpacks every pack of theirs (with ZGW 3 s of a start), so the next start with the
// same input serves it again: <table>.key holds the checksum of everything that went in. TOTK_RESTBL_CACHE=0 builds always.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <zstd.h>

#include "char_model.h"
#include "host.h"
#include "loadwin.h"
#include "restbl.h"
#include "rom_files.h"
#include "rom_start.h"
#include "sha256.h"

static const char keeps[] = "mod files that grew may fail to load";
enum { TABLE_MAX = 64 << 20, NAME = 4200 };

const char *rom_sizes_name(void) {
    static const char *name;
    if (!name) {
        uint64_t i = rom_match(&rom, "System/Resource/ResourceSizeTable.", ".rsizetable.zs", 0);
        name = i == ROM_NONE ? "" : rom_file(&rom, i).name;
    }
    return name;
}

// ---- the tables that come with the mods
typedef struct { char *path; int mod, other; } Shipped;
static struct { Shipped *at; size_t n; } shipped;

void rom_sizes_shipped(const char *path, int mod, int other) {
    Shipped *at = realloc(shipped.at, (shipped.n + 1) * sizeof *at);
    char *copy = strdup(path);
    rom_need(at && copy, "list of resource size tables");
    shipped.at = at;
    shipped.at[shipped.n++] = (Shipped){copy, mod, other};
}

static Restbl *unpacked(void *z, size_t n) {   // frees z
    size_t raw_n = 0;
    uint8_t *raw = z ? rom_unpack(z, n, &raw_n) : NULL;
    Restbl *t = raw && raw_n <= TABLE_MAX ? restbl_parse(raw, raw_n) : NULL;
    free(z), free(raw);
    return t;
}

typedef struct { int tables, merged, files, added, members, packs, noted; } Count;

static void merge_shipped(Restbl *out, const Restbl *game, Count *c) {
    for (size_t s = 0; s < shipped.n; s++) {
        uint64_t n = 0;
        void *z = plat_file_read(shipped.at[s].path, &n);
        Restbl *t = unpacked(z, (size_t)n);
        if (!t) {
            rt_log("RomFS: %s is not a resource size table; left out", shipped.at[s].path);
            continue;
        }
        c->tables++;
        if (!shipped.at[s].other) c->merged += restbl_merge(out, game, t);
        // one for another version speaks for its own mod's files only
        for (size_t k = 0; shipped.at[s].other && k < overlays.n; k++) {
            char buf[NAME];
            const char *key = restbl_key(overlays.at[k].name, buf, sizeof buf);
            if (overlays.at[k].mod == shipped.at[s].mod) c->merged += restbl_take(out, t, &key, 1);
        }
        restbl_free(t);
    }
}

// ---- the files. What has to be read of them is read on several threads; the table is changed on this one, in the list's
// order, so it comes out the same however the threads ran.
static int is_sized(const Overlay *o) { return o->mod >= 0 || o->from == FROM_LIST || o->sized; }
static int counts(const Overlay *o) { return is_sized(o) && strcmp(o->name, rom_sizes_name()); }

typedef struct { uint64_t size, mc; } Unpacked;   // mc: what a mesh codec file's header says, 0 without one
typedef struct { Unpacked now, was; RestblWants wants; int pack; } Found;   // pack: 1 read, -1 not a pack that can be
typedef struct { const Restbl *game; Found *at; } Reading;

static volatile size_t reading;   // for the loading window: the files looked at, then the packs
static uint64_t progress(void *ctx) { return (void)ctx, (uint64_t)reading; }

// The sizes the start of a file states: of the one at path, or of the image's at off when path is NULL.
static Unpacked look(const char *path, uint64_t off, uint64_t size, const char *name) {
    Unpacked u = {size, 0};
    int zs = rom_ends(name, ".zs"), mc = rom_ends(name, ".mc");
    if (!zs && !mc) return u;
    uint8_t head[18];   // the longest zstd frame header
    uint32_t n = size < sizeof head ? (uint32_t)size : (uint32_t)sizeof head;
    PlatFile *f = path ? plat_file_open(path) : NULL;
    int ok = f ? rom_pread(f, head, n, off) == n : !path && rom_image_read(head, n, off);
    if (f) plat_file_close(f);
    if (!ok) return u;
    if (zs) u.size = restbl_zs_size(head, n, size);
    else u.mc = restbl_mc_size(head, n);
    return u;
}

static void read_size(size_t k, void *ctx) {
    const Reading *r = ctx;
    const Overlay *o = &overlays.at[k];
    __atomic_fetch_add(&reading, 1, __ATOMIC_RELAXED);
    if (!counts(o)) return;
    char key[NAME];
    uint32_t entry;
    if (o->file != ROM_NONE && !restbl_get(r->game, restbl_key(o->name, key, sizeof key), &entry)) return;
    r->at[k].now = look(o->path, 0, o->id.size, o->name);
    if (o->file == ROM_NONE) return;
    RomFile game = rom_file(&rom, o->file);
    r->at[k].was = look(NULL, game.offset, game.size, o->name);
}

static void raise_files(Restbl *out, const Reading *r, Count *c) {
    for (size_t k = 0; k < overlays.n; k++) {
        const Overlay *o = &overlays.at[k];
        const Unpacked *now = &r->at[k].now, *was = &r->at[k].was;
        char key[NAME];
        uint32_t entry = 0, want;
        if (!counts(o)) continue;
        int mc = rom_ends(o->name, ".mc");
        restbl_key(o->name, key, sizeof key);
        if (o->file != ROM_NONE) {
            if (!restbl_get(r->game, key, &entry)) continue;   // one the game streams, without an entry
            want = restbl_grow(key, entry, was->size, now->size, mc);
        } else {
            want = restbl_estimate(key, mc ? now->size * 8 : now->size);   // packed several times smaller
        }
        if (mc) want = restbl_grow_mc(key, entry, want, was->mc, now->mc);
        c->added += o->file == ROM_NONE && want;
        c->files += want && restbl_raise(out, key, want);
    }
}

// ---- the packs. The game loads each member of a pack (Pack/**/*.pack.zs) as a resource with an entry of its own. A member
// that outgrew it loads, and then its heap runs out: 1.4.3 writes through a null pointer at main+0x21794c when the
// 0x68-byte object an .ainb member builds after its file no longer fits.
static int is_pack(const Overlay *o) { return counts(o) && rom_ends(o->name, ".pack.zs"); }

static void read_pack(size_t k, void *ctx) {
    const Reading *r = ctx;
    const Overlay *o = &overlays.at[k];
    __atomic_fetch_add(&reading, 1, __ATOMIC_RELAXED);
    if (!is_pack(o)) return;
    uint64_t zn = 0;
    size_t n = 0, was_zn = 0, was_n = 0;
    void *z = plat_file_read(o->path, &zn), *was_z = rom_original(o->file, &was_zn);
    uint8_t *now = z ? rom_unpack(z, (size_t)zn, &n) : NULL, *was = was_z ? rom_unpack(was_z, was_zn, &was_n) : NULL;
    // without the game's copy its members count as new, which only makes the entries larger
    r->at[k].pack = now && !restbl_pack_wants(r->game, now, n, was, was_n, &r->at[k].wants) ? 1 : -1;
    free(z), free(was_z), free(now), free(was);
}

typedef struct { const Overlay *o; Count *c; } Note;
static void note(const char *key, uint32_t was, uint32_t now, void *ctx) {
    const Note *n = ctx;
    if (n->c->noted++ < 16)
        rt_log("RomFS: resource size table: %s in %s (%s): entry %u -> %u", key, n->o->name, rom_owner(n->o), was, now);
}

static void raise_members(Restbl *out, Reading *r, Count *c) {
    size_t any = 0;
    for (size_t k = 0; k < overlays.n && !any; k++) any = (size_t)is_pack(&overlays.at[k]);
    if (!any) return;
    if (!rom_dictionaries()) {
        rt_log("RomFS: no zstd dictionary in Pack/ZsDic.pack.zs; the members of mods' packs keep their entries");
        return;
    }
    rom_each(overlays.n, read_pack, r, "restbl packs");
    int bad = 0;
    for (size_t k = 0; k < overlays.n; k++) {
        const Overlay *o = &overlays.at[k];
        Found *f = &r->at[k];
        int raised = f->pack > 0 ? restbl_wants_apply(out, &f->wants, note, &(Note){o, c}) : 0;
        if ((f->pack < 0 || raised < 0) && bad++ < 4)
            rt_log("RomFS: %s (%s) is not a pack this build reads; its members keep their entries", o->name, rom_owner(o));
        if (raised > 0) c->members += raised, c->packs++;
        if (f->pack) restbl_wants_free(&f->wants);
    }
    if (c->noted > 16) rt_log("RomFS: resource size table: %d more entries of pack members raised", c->noted - 16);
}

// ---- learned room: a resource whose heap ran out just before a crash at an earlier start (mod_heaps.c) gets half its
// entry and 16 KiB more for each such crash; one the table lacks 64 KiB for each.
typedef struct { Restbl *t; Count *c; } Learned;
static void raise_learned(const char *key, int crashes, void *ctx) {
    const Learned *l = ctx;
    uint32_t entry = 0;
    uint64_t n = (uint64_t)crashes, want = n * 65536;
    if (restbl_get(l->t, key, &entry) && entry) want = entry + n * (entry / 2 + 16384);
    want = (want + 31) & ~31ull;
    if (want > 0xffffffe0u) want = 0xffffffe0u;
    if (!restbl_raise(l->t, key, (uint32_t)want)) return;
    l->c->files++;
    rt_log("RomFS: resource size table: %s: entry %u -> %u, learned from %d earlier crash%s (mods/heap-room.txt)", key,
           entry, (unsigned)want, crashes, crashes == 1 ? "" : "es");
}

// ---- the table of the last start
// The key covers whatever can change the result: the program (its merge, its game version and index), the image and the
// game's table in it, every shipped table, every served file with its place in the order, and the few settings
// that take part. Files count by size and times, as romfs_open checks them; a texture pack takes longer to hash than the
// table to build.
enum { KEY_VERSION = 4, FITS = 1, TABLE = 2 };   // what the last build gave: nothing to serve, or a table
typedef struct { char magic[8]; uint32_t version, gave; uint8_t input[32], table[32]; } Key;
static const char MAGIC[8] = {'T', 'O', 'T', 'K', 'R', 'S', 'Z', 'C'};

static void key_path(char out[2300]) {
    const char *name = rom_sizes_name(), *slash = strrchr(name, '/');
    rom_need(snprintf(out, 2300, "%s/mods/%s.key", rt_config()->profile, slash ? slash + 1 : name) < 2300, "table key path");
}

static void add_text(Sha256 *h, const char *s) { sha256_update(h, s, strlen(s) + 1); }
static void add_number(Sha256 *h, uint64_t v) { sha256_update(h, &v, sizeof v); }
static void add_stamp(Sha256 *h, const char *path, const PlatFileId *id) {
    add_text(h, path);
    add_number(h, id->volume), add_number(h, id->file_id), add_number(h, id->size);
    add_number(h, id->write_time), add_number(h, id->create_time);
}
static int add_file(Sha256 *h, const char *path) {
    PlatFileId id = {0};
    int ok = rom_stamp(path, &id);
    add_stamp(h, path, &id);
    return ok;
}

static int input_of(uint8_t out[32]) {   // 0: no key, the table is built
    char exe[2100];
    Sha256 h;
    sha256_init(&h);
    add_number(&h, KEY_VERSION);
    add_text(&h, rt_port_version);
    if (!plat_exe_path(exe, sizeof exe) || !add_file(&h, exe)) return 0;
    PlatFileId id;
    rom_image_stamp(&id);
    add_stamp(&h, rom_image_path(), &id);
    RomFile game = rom_file(&rom, rom_find(&rom, rom_sizes_name()));
    add_number(&h, game.offset), add_number(&h, game.size);
    add_number(&h, shipped.n);
    for (size_t s = 0; s < shipped.n; s++) {
        add_number(&h, (uint64_t)shipped.at[s].mod), add_number(&h, (uint64_t)shipped.at[s].other);
        add_file(&h, shipped.at[s].path);
    }
    add_number(&h, overlays.n);
    for (size_t k = 0; k < overlays.n; k++) {
        const Overlay *o = &overlays.at[k];
        add_text(&h, o->name);
        add_number(&h, o->file), add_number(&h, (uint64_t)o->from), add_number(&h, (uint64_t)o->mod);
        add_number(&h, (uint64_t)o->part), add_number(&h, o->sized);
        add_stamp(&h, o->path, &o->id);
    }
    add_number(&h, (uint64_t)restbl_byml_items);
    add_text(&h, char_model_drawn());
    const char *learned = mod_heaps_learned_file();
    if (learned) add_file(&h, learned);
    sha256_final(&h, out);
    return 1;
}

static void remember(const uint8_t input[32], int gave, const uint8_t table[32]) {
    char path[2300];
    key_path(path);
    Key k = {.version = KEY_VERSION, .gave = (uint32_t)gave};
    memcpy(k.magic, MAGIC, sizeof MAGIC), memcpy(k.input, input, 32);
    if (table) memcpy(k.table, table, 32);
    *strrchr(path, '/') = 0;
    plat_file_mkdir_p(path);
    key_path(path);
    if (!plat_file_write_atomic(path, &k, sizeof k))
        rt_log("RomFS: cannot write %s; the resource size table is built at every start", path);
}

// Why the last start's result cannot be used; NULL when it is in use now.
static const char *reuse(const uint8_t input[32], int *gave) {
    char path[2300];
    Key k;
    uint64_t n = 0, zn = 0;
    key_path(path);
    uint8_t *had = plat_file_read(path, &n), sum[32];
    int ok = had && n == sizeof k;
    if (ok) memcpy(&k, had, sizeof k);
    free(had);
    if (!ok || memcmp(k.magic, MAGIC, sizeof MAGIC) || k.version != KEY_VERSION || (k.gave != FITS && k.gave != TABLE))
        return "no usable key from an earlier start";
    if (memcmp(k.input, input, 32)) return "the mods, the game files or the build changed since the last start";
    *gave = (int)k.gave;
    if (k.gave == FITS) return NULL;
    path[strlen(path) - 4] = 0;   // the table is beside its key
    uint8_t *z = plat_file_read(path, &zn);
    if (z) sha256(z, (size_t)zn, sum);
    if (!z || memcmp(sum, k.table, 32)) {
        free(z);
        return "the kept table is missing or damaged";
    }
    return rom_make(rom_sizes_name(), z, (size_t)zn, "mods", "merged resource sizes, kept from the last start", keeps)
               ? NULL : "the kept table cannot be served";
}

// ---- all of it
static double ms_since(uint64_t t0) { return (double)(plat_now_ns() - t0) / 1e6; }

void rom_sizes_build(void) {
    const char *name = rom_sizes_name();
    int any = *char_model_drawn() != 0;
    for (size_t k = 0; k < overlays.n && !any; k++) any = is_sized(&overlays.at[k]);
    if (!any || !*name) return;
    uint64_t t0 = plat_now_ns(), file = rom_find(&rom, name);
    uint8_t input[32], sum[32];
    restbl_byml_items = rt_knob("RESTBL_BYML_ITEMS", "1");
    int keep = rt_knob("RESTBL_CACHE", "1") && input_of(input), gave = 0;
    if (keep) {
        const char *why = reuse(input, &gave);
        if (!why) {
            rt_log("RomFS: resource size table: the mods' files are the ones of the last start: %s (%.0f ms)",
                   gave == TABLE ? "its merged table is used" : "they fit the game's entries", ms_since(t0));
            return;
        }
        rt_log("RomFS: resource size table: built again: %s", why);
    }
    size_t n = 0;
    void *z = rom_original(file, &n), *z2 = z ? malloc(n) : NULL;
    if (z2) memcpy(z2, z, n);
    Restbl *game = unpacked(z, n), *out = unpacked(z2, n);
    if (!game || !out) {
        rt_log("RomFS: cannot read the resource size table %s; %s", name, keeps);
        restbl_free(game), restbl_free(out);
        return;
    }
    Count c = {0};
    Reading r = {game, calloc(overlays.n + 1, sizeof *r.at)};
    rom_need(r.at != NULL, "sizes of the mods' files");
    merge_shipped(out, game, &c);
    reading = 0;
    lw_count(LW_FILES, 2 * (uint64_t)overlays.n, progress, NULL);
    rom_each(overlays.n, read_size, &r, "restbl files");
    raise_files(out, &r, &c);
    raise_members(out, &r, &c);
    lw_count_end(LW_FILES);
    c.files += char_model_sizes(out);
    mod_heaps_restbl_learned(raise_learned, &(Learned){out, &c});
    free(r.at);
    restbl_free(game);
    // A mod's own table is never served as it is: it was made for the game's other files and says nothing of other mods'.
    int changed = c.merged || c.files || c.members || overlay_find(&overlays, file, name);
    size_t raw_n = 0, zn = 0;
    uint8_t *raw = changed ? restbl_write(out, &raw_n) : NULL;
    restbl_free(out);
    if (!changed) {
        rt_log("RomFS: resource size table: the mods' files fit the game's entries (%.0f ms)", ms_since(t0));
        if (keep) remember(input, FITS, NULL);
        return;
    }
    uint8_t *packed = raw ? rom_pack(raw, raw_n, NULL, &zn) : NULL;
    free(raw);
    if (!packed) {
        rt_log("RomFS: cannot pack the merged resource size table; %s", keeps);
        return;
    }
    sha256(packed, zn, sum);
    if (!rom_make(name, packed, zn, "mods", "merged resource sizes", keeps)) return;
    rt_log("RomFS: resource size table: %d tables merged (%d entries), %d entries raised for mod files (%d added files "
           "estimated), %d for members of %d mod packs, %.0f ms", c.tables, c.merged, c.files, c.added, c.members, c.packs,
           ms_since(t0));
    if (keep) remember(input, TABLE, sum);
}
