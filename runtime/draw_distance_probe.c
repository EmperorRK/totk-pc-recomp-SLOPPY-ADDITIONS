// --probe-draw-distance: the draw distance rules (draw_distance.c) on small files made here, sound and damaged ones.
// Needs no game files.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "host.h"

typedef struct { uint8_t at[1024]; uint32_t n; } File;

static uint32_t bytes(File *f, const void *data, uint32_t n) {
    uint32_t at = f->n;
    memcpy(f->at + at, data, n);
    f->n = (at + n + 3) & ~3u;
    return at;
}
static uint32_t word(File *f, uint32_t v) { return bytes(f, &v, 4); }
static void set(File *f, uint32_t at, uint32_t v) { memcpy(f->at + at, &v, 4); }
static uint32_t bits(float v) { uint32_t u; memcpy(&u, &v, 4); return u; }
static float number(const File *f, uint32_t at) { float v; memcpy(&v, f->at + at, 4); return v; }

// A BYML string table; its place
static uint32_t strings(File *f, const char *const *s, uint32_t n) {
    uint32_t table = word(f, n << 8 | 0xc2), slots = f->n;
    f->n += 4 * (n + 1);
    for (uint32_t i = 0; i < n; i++) set(f, slots + 4 * i, bytes(f, s[i], (uint32_t)strlen(s[i]) + 1) - table);
    set(f, slots + 4 * n, f->n - table);
    return table;
}

enum { ACTORS = 5 };   // the types of five elements need padding before their values
typedef struct { File f; uint32_t keys, names, shown[ACTORS], loaded[ACTORS]; } Actors;

static Actors actors(const char *category, float shown, float loaded) {
    static const char *const keys[] = {"Category", "DisplayRadius", "LoadRadius"};
    static const uint8_t dicts[ACTORS] = {0xc1, 0xc1, 0xc1, 0xc1, 0xc1};
    Actors a = {0};
    File *f = &a.f;
    bytes(f, "YB\7\0", 4);
    f->n = 16;
    set(f, 4, a.keys = strings(f, keys, 3));
    set(f, 8, a.names = strings(f, &category, 1));
    set(f, 12, word(f, ACTORS << 8 | 0xc0));
    bytes(f, dicts, sizeof dicts);
    uint32_t records = f->n;
    f->n += 4 * ACTORS;
    for (int i = 0; i < ACTORS; i++) {
        set(f, records + 4 * (uint32_t)i, word(f, 3 << 8 | 0xc1));
        word(f, 0u | 0xa0u << 24), word(f, 0);
        word(f, 1u | 0xd2u << 24), a.shown[i] = word(f, bits(shown));
        word(f, 2u | 0xd2u << 24), a.loaded[i] = word(f, bits(loaded));
    }
    return a;
}

typedef struct { File f; uint32_t end, middle; } Pack;   // the place of the member's end and of its number

static Pack lod_pack(const char *member, uint32_t middle) {
    static const char *const key = "AreaMiddle0DistanceScale";
    Pack p = {0};
    File *f = &p.f, table = {0};
    bytes(&table, "YB\7\0", 4);
    table.n = 16;
    set(&table, 4, strings(&table, &key, 1));
    set(&table, 12, word(&table, 1 << 8 | 0xc1));
    word(&table, 0u | 0xd1u << 24);
    uint32_t value = word(&table, middle);
    bytes(f, "SARC", 4), word(f, 0xfeff0014), word(f, 0), word(f, 0), word(f, 0x100);
    bytes(f, "SFAT", 4), word(f, 1 << 16 | 12), word(f, 0x65);
    word(f, 0), word(f, 1 << 24), word(f, 0), p.end = word(f, table.n);
    bytes(f, "SFNT", 4), word(f, 8), bytes(f, member, (uint32_t)strlen(member) + 1);
    set(f, 12, f->n);
    p.middle = bytes(f, table.at, table.n) + value;
    set(f, 8, f->n);
    return p;
}

int probe_draw_distance(void) {
    int bad = 0;
#define MUST(c) do { if (!(c)) bad++, fprintf(stderr, "FAIL draw_distance: line %d: %s\n", __LINE__, #c); } while (0)
    static const char *const scenery[] = {"MapStatic", "MapMerged", "MapActive", "MapActiveNearOnly", "ObjectGeneral",
                                          "ObjectGeneralActive", "ObjectStatic", "ObjectImmortal", "Cave"};
    static const struct { int preset; float shown, loaded, want_shown, want_loaded; int changed; } radii[] = {
        {0, 100, 150, 100, 150, 0},            // off
        {1, 100, 150, 120, 150, 1},            // loaded far enough already
        {2, 100, 150, 135, 155, 2},
        {3, 100, 100, 150, 170, 2},
        {3, 900, 940, 1000, 1020, 2},          // the most there is
        {3, 900, 1100, 1000, 1100, 1},         // never less than it was
        {3, 1000, 1010, 1000, 1010, 0},
        {1, NAN, 150, NAN, 150, 0},
        {1, 100, INFINITY, 100, INFINITY, 0},
        {1, -5, 150, -5, 150, 0},
    };
    for (size_t r = 0; r < sizeof radii / sizeof *radii; r++) {
        Actors a = actors(scenery[r % 9], radii[r].shown, radii[r].loaded);
        MUST(draw_distance_patch_actor_table(a.f.at, a.f.n, radii[r].preset) == ACTORS * radii[r].changed);
        for (int i = 0; i < ACTORS; i++) {
            float shown = number(&a.f, a.shown[i]), loaded = number(&a.f, a.loaded[i]);
            MUST(isnan(shown) ? isnan(radii[r].want_shown) : fabsf(shown - radii[r].want_shown) < 1e-3f);
            MUST(loaded == radii[r].want_loaded || fabsf(loaded - radii[r].want_loaded) < 1e-3f);
        }
    }
    for (size_t i = 0; i < 9; i++) {
        Actors a = actors(scenery[i], 100, 100);
        MUST(draw_distance_patch_actor_table(a.f.at, a.f.n, 1) == 2 * ACTORS);
    }
    Actors a = actors("Dynamic", 100, 100);
    MUST(draw_distance_patch_actor_table(a.f.at, a.f.n, 1) == 0);

    // Damaged tables: a name outside its table, a key without an end, a record outside the file, no BYML at all
    a = actors("Cave", 100, 100);
    set(&a.f, a.names + 4, UINT32_MAX);
    MUST(draw_distance_patch_actor_table(a.f.at, a.f.n, 1) < 0);
    a = actors("Cave", 100, 100);
    a.f.at[a.f.n - 1] = 'x';
    set(&a.f, a.keys + 4, a.f.n - 1 - a.keys);
    MUST(draw_distance_patch_actor_table(a.f.at, a.f.n, 1) < 0);
    a = actors("Cave", 100, 100);
    MUST(draw_distance_patch_actor_table(a.f.at, a.loaded[ACTORS - 1], 1) < 0);
    MUST(draw_distance_patch_actor_table("no table of any kind", 20, 1) < 0);

    Pack p = lod_pack("Component/LODParam/Test.bgyml", 5);
    MUST(draw_distance_patch_lod_pack(p.f.at, p.f.n, 0) == 0 && p.f.at[p.middle] == 5);
    MUST(draw_distance_patch_lod_pack(p.f.at, p.f.n, 3) == 1 && p.f.at[p.middle] == 8);
    MUST(draw_distance_patch_lod_pack(p.f.at, p.f.n, 1) == 0 && p.f.at[p.middle] == 8);   // further already
    set(&p.f, p.end, UINT32_MAX);
    MUST(draw_distance_patch_lod_pack(p.f.at, p.f.n, 3) < 0);
    p = lod_pack("Component/Other/Test.bgyml", 5);
    MUST(draw_distance_patch_lod_pack(p.f.at, p.f.n, 3) == 0);
#undef MUST
    if (bad) fprintf(stderr, "draw_distance probe: %d failures\n", bad);
    else fprintf(stderr, "draw_distance probe: all ok\n");
    return bad != 0;
}
