// Draw distance (TOTK_DRAW_DISTANCE = off, subtle, balanced or extended, read at start): trees, rocks, ruins and other
// scenery that never moves appears further away, and keeps its middle level of detail for longer.
//
// romfs.c serves two files of the game with numbers changed where they stand (draw_distance_overlay):
//  - RSDB/ActorInfo.Product.<version>.rstbl.byml.zs, a record per actor. DisplayRadius, how far away an actor is shown,
//    is multiplied and ends at 1000 m. LoadRadius, how far away it is loaded, becomes at least 20 m more, to 1050 m,
//    and never less than it was.
//  - Pack/ResidentCommon.pack.zs, whose LODParam tables end the middle level of detail at AreaMiddle0DistanceScale times
//    10 m, 50 m in the game.
//
// More actors at once need more room, and an actor heap that overflows brings a Blood Moon: resolution.c enlarges the
// heap and memory.c the pool it comes from by what draw_distance_actor_heap_extra_* give.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "cfg.h"
#include "gamefile.h"
#include "host.h"
#include "restbl.h"

enum { BY_FLOAT = 0xd2 };

static const struct {
    const char *name;
    float times;       // the radii
    int32_t middle;    // AreaMiddle0DistanceScale
    uint32_t heap_mib;
} presets[] = {
    {"off", 1, 0, 0},
    {"subtle", 1.2f, 6, 32},
    {"balanced", 1.35f, 7, 32},
    {"extended", 1.5f, 8, 64},
};
enum { PRESETS = sizeof presets / sizeof *presets };

int draw_distance_preset(void) {
    const char *name = cfg_value("TOTK_DRAW_DISTANCE");
    int p = name ? PRESETS - 1 : 0;
    while (p && strcmp(name, presets[p].name)) p--;
    return p;
}

uint64_t draw_distance_actor_heap_extra_kib(void) { return (uint64_t)presets[draw_distance_preset()].heap_mib << 10; }
uint64_t draw_distance_actor_heap_extra_bytes(void) { return draw_distance_actor_heap_extra_kib() << 10; }

static int open_table(Byml *b, const uint8_t *p, size_t n) { return byml_open(b, p, n) && !b->big && p[2] == 7 && !p[3]; }

// ---- the actors
// Whether actors of a Category are scenery. The list is from TromptZ's TotK Draw Distance Patcher, contributed under
// this repository's license.
static int is_scenery(const char *category) {
    static const char *const scenery[] = {"MapStatic", "MapMerged", "MapActive", "MapActiveNearOnly", "ObjectGeneral",
                                          "ObjectGeneralActive", "ObjectStatic", "ObjectImmortal", "Cave"};
    for (size_t i = 0; i < sizeof scenery / sizeof *scenery; i++)
        if (!strcmp(category, scenery[i])) return 1;
    return 0;
}

// The three values of an actor's record that count here; the radii as places in the file, 0 for one it lacks
typedef struct { const char *category; size_t shown, loaded; } Actor;

// 0 when the record is damaged
static int read_actor(const Byml *b, uint32_t off, Actor *a) {
    *a = (Actor){0};
    if (off < 16 || off > b->n - 4 || b->p[off] != BY_DICT) return 0;
    uint32_t fields = u24le(b->p + off + 1);
    if (off + 4 + (uint64_t)fields * 8 > b->n) return 0;
    for (size_t at = off + 4; fields; fields--, at += 8) {
        const char *key = byml_table(b, b->keys, u24le(b->p + at));
        uint8_t type = b->p[at + 3];
        if (!key) return 0;
        if (type == BY_STR && !strcmp(key, "Category")) {
            if (!(a->category = byml_table(b, b->strings, u32le(b->p + at + 4)))) return 0;
        } else if (type == BY_FLOAT) {
            if (!strcmp(key, "DisplayRadius")) a->shown = at + 4;
            if (!strcmp(key, "LoadRadius")) a->loaded = at + 4;
        }
    }
    return 1;
}

static float float_at(const uint8_t *p, size_t at) {
    float v;
    memcpy(&v, p + at, 4);
    return v;
}

// Writes v at `at` when that is more than what stands there; 1 when it was
static int raise(uint8_t *p, size_t at, float v) {
    if (!(v > float_at(p, at))) return 0;
    memcpy(p + at, &v, 4);
    return 1;
}

// The numbers changed in an ActorInfo table, -1 for a table that is none
int draw_distance_patch_actor_table(void *data, size_t n, int preset) {
    uint8_t *p = data, type;
    Byml b;
    uint32_t record;
    int changed = 0;
    if (preset < 1 || preset >= PRESETS) return 0;
    if (!open_table(&b, p, n) || p[b.root] != BY_ARRAY) return -1;
    uint32_t count = u24le(p + b.root + 1);
    for (uint32_t i = 0; i < count; i++) {
        Actor a;
        if (!byml_at(&b, b.root, i, &type, &record)) return -1;
        if (type != BY_DICT) continue;
        if (!read_actor(&b, record, &a)) return -1;
        if (!a.category || !a.shown || !a.loaded || !is_scenery(a.category)) continue;
        float shown = float_at(p, a.shown), loaded = float_at(p, a.loaded);
        if (!isfinite(shown) || !isfinite(loaded) || !(shown > 0) || !(loaded > 0)) continue;
        shown = fminf(shown * presets[preset].times, 1000);
        if (!raise(p, a.shown, shown)) continue;
        changed += 1 + raise(p, a.loaded, fminf(shown + 20, 1050));
    }
    return changed;
}

// ---- the levels of detail
typedef struct { uint8_t *pack; int32_t middle; int changed; } Lod;

static void lod_member(const char *name, const uint8_t *data, size_t size, void *ctx) {
    static const char folder[] = "Component/LODParam/", ending[] = ".bgyml";
    Lod *l = ctx;
    size_t len = strlen(name);
    Byml b;
    uint8_t type;
    int32_t now;
    if (strncmp(name, folder, sizeof folder - 1) || len < sizeof ending || strcmp(name + len + 1 - sizeof ending, ending) ||
        !open_table(&b, data, size))
        return;
    size_t at = byml_place(&b, b.root, "AreaMiddle0DistanceScale", &type);
    if (!at || type != BY_INT) return;
    memcpy(&now, data + at, 4);
    if (now >= l->middle) return;
    memcpy(l->pack + (data - l->pack) + at, &l->middle, 4);
    l->changed++;
}

// The numbers changed in the pack's LODParam tables, -1 for a pack that is none
int draw_distance_patch_lod_pack(void *data, size_t n, int preset) {
    if (preset < 1 || preset >= PRESETS) return 0;
    Lod l = {data, presets[preset].middle, 0};
    return restbl_sarc_each(data, n, lod_member, &l) ? l.changed : -1;
}

// ---- the files
typedef struct { const char *file; int preset, actors; } Job;

static int change(uint8_t *raw, size_t size, void *ctx) {
    const Job *j = ctx;
    int n = (j->actors ? draw_distance_patch_actor_table : draw_distance_patch_lod_pack)(raw, size, j->preset);
    if (n > 0) rt_log("draw_distance: %s: %d values, preset %s (TOTK_DRAW_DISTANCE)", j->file, n, presets[j->preset].name);
    else rt_log("draw_distance: %s: no distance or LOD table this build knows; the game's values stay", j->file);
    return n > 0;
}

int draw_distance_pack_build(const char *rel, int is_actor, const void *in, size_t n, const void *zsdic, size_t zsdic_n,
                             void **out, size_t *out_n) {
    Job j = {rel, draw_distance_preset(), is_actor};
    char what[160];
    *out = NULL;
    snprintf(what, sizeof what, "draw_distance: %s", rel);
    return j.preset && pack_zs_rewrite(what, in, n, zsdic, zsdic_n, out, out_n, change, &j);
}
