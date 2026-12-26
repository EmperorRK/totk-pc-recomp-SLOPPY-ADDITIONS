// Scenery: fog, bloom, light and cloud settings (TOTK_SCENERY_*, read at start) that scale the numbers in the game's
// environment tables, the way palette mods do, but computed from the files the player has. Each setting is a percent;
// 100 leaves the game's own value. rom_made.c serves a copy of four packs with the values changed (scenery_*_build):
//   Pack/EnvPalette.pack.zs           WorldMgr/ResEnvPalette: the open-world palettes, one per weather and time of day
//                                     (Prequel_MainField_Bluesky_3_Noon, ..._7_Night): distance fog, bloom, sun light
//   Pack/CavePalette.pack.zs          WorldMgr/CavePalette: one per cave region: fog, light colour, bloom
//   Pack/Bootup.Nin_NX_NVN.pack.zs    WorldMgr/PrequelCwCloud, PrequelPrCloud, PrequelSkyPalette (the cloud layers),
//                                     ResClimate_StaticPalette (the fog seen from the sky islands), PrequelIndoorPalette
//                                     (indoor fog and bloom)
//   Pack/Actor/Player.pack.zs         PointLight/LightObjectParam: the lights Link's own gear gives off
// A mod's or the merged mods' copy of a pack is the base when one is served (rom_files.c rom_served), so a palette mod
// keeps its look and the settings apply on top.
//
// Every member of a pack is a BYML v7 table. A float or bool in a table lives in the table's own entry, so the new
// value takes the old one's four bytes and nothing moves: no node is added, a key a palette leaves to its $parent
// stays inherited (the parent palette, in the same pack, is changed instead). BYML may share one container between
// two keys of a file when their contents are equal; a container reached through keys that the rules treat
// differently is left alone (logged), so one setting never changes another's value.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "scenery.h"

#ifndef SCENERY_NO_RUNTIME
#include <zstd.h>

#include "cfg.h"
#include "host.h"
#include "sarc.h"
#endif

// ---- the settings

static const char *const setting_names[SCENERY_COUNT] = {
    [SCENERY_SKY_FOG] = "TOTK_SCENERY_SKY_FOG",
    [SCENERY_CAVE_FOG] = "TOTK_SCENERY_CAVE_FOG",
    [SCENERY_INDOOR_FOG] = "TOTK_SCENERY_INDOOR_FOG",
    [SCENERY_BLOOM] = "TOTK_SCENERY_BLOOM",
    [SCENERY_DAY_LIGHT] = "TOTK_SCENERY_DAY_LIGHT",
    [SCENERY_NIGHT_LIGHT] = "TOTK_SCENERY_NIGHT_LIGHT",
    [SCENERY_CAVE_LIGHT] = "TOTK_SCENERY_CAVE_LIGHT",
    [SCENERY_GLOW] = "TOTK_SCENERY_GLOW",
    [SCENERY_CLOUD_DENSITY] = "TOTK_SCENERY_CLOUD_DENSITY",
    [SCENERY_CLOUD_OPACITY] = "TOTK_SCENERY_CLOUD_OPACITY",
    [SCENERY_CLOUD_SIZE] = "TOTK_SCENERY_CLOUD_SIZE",
    [SCENERY_CLOUD_SPEED] = "TOTK_SCENERY_CLOUD_SPEED",
    [SCENERY_CLOUD_HIGH] = "TOTK_SCENERY_CLOUD_HIGH",
    [SCENERY_GLOW_REACH] = "TOTK_SCENERY_GLOW_REACH",
    [SCENERY_SKY_BIOMES] = "TOTK_SCENERY_SKY_BIOMES",
};

const char *scenery_setting_name(int s) { return s >= 0 && s < SCENERY_COUNT ? setting_names[s] : NULL; }

// Each percent's range; the menu and cfg_table.c use the same bounds. INDOOR_FOG, CLOUD_HIGH and SKY_BIOMES are switches
// (0 or 1).
static const float lo[SCENERY_COUNT] = {
    [SCENERY_SKY_FOG] = 25, [SCENERY_CAVE_FOG] = 0, [SCENERY_INDOOR_FOG] = 0,
    [SCENERY_BLOOM] = 0, [SCENERY_DAY_LIGHT] = 50, [SCENERY_NIGHT_LIGHT] = 10, [SCENERY_CAVE_LIGHT] = 10,
    [SCENERY_GLOW] = 25, [SCENERY_CLOUD_DENSITY] = 25, [SCENERY_CLOUD_OPACITY] = 0, [SCENERY_CLOUD_SIZE] = 25,
    [SCENERY_CLOUD_SPEED] = 0, [SCENERY_CLOUD_HIGH] = 0, [SCENERY_GLOW_REACH] = 50, [SCENERY_SKY_BIOMES] = 0,
};
static const float hi[SCENERY_COUNT] = {
    [SCENERY_SKY_FOG] = 400, [SCENERY_CAVE_FOG] = 300, [SCENERY_INDOOR_FOG] = 1,
    [SCENERY_BLOOM] = 300, [SCENERY_DAY_LIGHT] = 200, [SCENERY_NIGHT_LIGHT] = 200, [SCENERY_CAVE_LIGHT] = 200,
    [SCENERY_GLOW] = 300, [SCENERY_CLOUD_DENSITY] = 400, [SCENERY_CLOUD_OPACITY] = 350, [SCENERY_CLOUD_SIZE] = 400,
    [SCENERY_CLOUD_SPEED] = 400, [SCENERY_CLOUD_HIGH] = 1, [SCENERY_GLOW_REACH] = 400, [SCENERY_SKY_BIOMES] = 1,
};

int scenery_is_switch(int s) { return s == SCENERY_INDOOR_FOG || s == SCENERY_CLOUD_HIGH || s == SCENERY_SKY_BIOMES; }

// A switch's value that changes nothing: the indoor fog stays on, the other switches stay off.
static float switch_default(int s) { return s == SCENERY_INDOOR_FOG ? 1.0f : 0.0f; }

float scenery_clamp(int s, float v) {
    if (v != v) return scenery_is_switch(s) ? switch_default(s) : 100.0f;
    return v < lo[s] ? lo[s] : v > hi[s] ? hi[s] : v;
}

// The factors that change nothing: 1 for each percent, each switch at its default.
void scenery_factors_default(float f[SCENERY_COUNT]) {
    for (int i = 0; i < SCENERY_COUNT; i++) f[i] = scenery_is_switch(i) ? switch_default(i) : 1.0f;
}

// ---- BYML v7

static uint32_t rd32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static size_t rd24(const uint8_t *p) { return (size_t)p[0] | (size_t)p[1] << 8 | (size_t)p[2] << 16; }

enum { T_STR = 0xa0, T_ARRAY = 0xc0, T_DICT = 0xc1, T_KEYS = 0xc2, T_BOOL = 0xd0, T_FLOAT = 0xd2 };

typedef struct {
    uint8_t *p;
    size_t n;
    uint32_t keys;   // the key table's offset
} Byml;

static const char *key_at(const Byml *b, size_t index) {
    uint32_t t = b->keys;
    if (t < 16 || t > b->n - 4 || b->p[t] != T_KEYS) return NULL;
    size_t count = rd24(b->p + t + 1);
    if (index >= count || count > (b->n - t - 4) / 4) return NULL;
    uint32_t off = rd32(b->p + t + 4 + index * 4);
    if (off < 4 + count * 4 || off >= b->n - t) return NULL;
    const char *s = (const char *)b->p + t + off;
    return memchr(s, 0, b->n - t - off) ? s : NULL;
}

static int container_ok(const Byml *b, uint32_t off) {
    return off >= 16 && off <= b->n - 4 && !(off & 3) && (b->p[off] == T_ARRAY || b->p[off] == T_DICT);
}

// ---- rules

enum { OP_MUL, OP_DIV, OP_ZERO_IF_OFF, OP_FALSE_IF_CHANGED };

// One change: in members whose path contains `member` (and, when `when` is set, whose palette name passes it), a float
// under `key` (or, with `channel`, the channel R, G, B or A, or "RGB" for the three colours, of the colour dict under
// `key`) is multiplied by (or divided by) the setting's factor raised to `power`, then clamped to [min, max].
typedef struct {
    int setting;
    const char *member;
    int (*when)(const char *member);
    const char *key, *channel;
    int op;
    float power, min, max;
} Rule;

#define NOLIM -1e30f, 1e30f

// The palette's time of day, from the name the game gives the open-world palettes (Prequel_MainField_Bluesky_7_Night,
// ZonaiSky_Bluesky_3_Noon, MainField_SandStormSmall_Night, KorokForest_Hole_Noon). A name without a time (a cutscene's
// or a dungeon's own palette) is neither: the light settings leave it as the game made it.
static int is_night(const char *m) { return strstr(m, "_Night") != NULL; }
static int is_day(const char *m) {
    static const char *const t[] = {"_Sunrise", "_Morning", "_Noon", "_Evening", "_Sunset"};
    for (size_t i = 0; i < sizeof t / sizeof *t; i++)
        if (strstr(m, t[i])) return 1;
    return 0;
}

#define ENV "/ResEnvPalette/"
#define CAVE "/CavePalette/"
#define CW "/PrequelCwCloud/"
#define PR "/PrequelPrCloud/"
#define SKY "/PrequelSkyPalette/"
#define INDOOR "/PrequelIndoorPalette/"
#define STATIC "/ResClimate_StaticPalette/"
#define LIGHT "/LightObjectParam/"

static const Rule rules[] = {
    // The fog over the land is not here: the Fog setting scales it live in the game's light block (vk_frame.c).
    // Fog seen from the sky islands: the scattering fog's density and how far it reaches.
    {SCENERY_SKY_FOG, STATIC, NULL, "ScatterFog_Density", NULL, OP_MUL, 1, 0, 8},
    {SCENERY_SKY_FOG, STATIC, NULL, "ScatterFog_Far", NULL, OP_DIV, 1, NOLIM},
    {SCENERY_SKY_FOG, STATIC, NULL, "YFog_End", NULL, OP_DIV, 1, NOLIM},
    // Cave fog: the fog colour's opacity and the volume fog.
    {SCENERY_CAVE_FOG, CAVE, NULL, "FogColor", "A", OP_MUL, 1, 0, 1},
    {SCENERY_CAVE_FOG, CAVE, NULL, "VolumeFogColor", "A", OP_MUL, 1, 0, 1},
    {SCENERY_CAVE_FOG, CAVE, NULL, "CalcVolumeMaskIntencity", NULL, OP_MUL, 1, 0, 8},
    // Indoor fog off: the indoor palettes' volume mask goes to 0.
    {SCENERY_INDOOR_FOG, INDOOR, NULL, "CalcVolumeMaskIntencity", NULL, OP_ZERO_IF_OFF, 1, NOLIM},
    // Bloom: its strength in every palette that has one (the game spells it two ways). 0 turns it off.
    {SCENERY_BLOOM, ENV, NULL, "BloomIntensity", NULL, OP_MUL, 1, 0, 16},
    {SCENERY_BLOOM, CAVE, NULL, "BloomIntencity", NULL, OP_MUL, 1, 0, 16},
    {SCENERY_BLOOM, INDOOR, NULL, "BloomIntencity", NULL, OP_MUL, 1, 0, 16},
    // Day light: the sun's and the sky's light in the day palettes.
    {SCENERY_DAY_LIGHT, ENV, is_day, "BgDifIntensity", NULL, OP_MUL, 1, 0, 64},
    {SCENERY_DAY_LIGHT, ENV, is_day, "AmbientScale", NULL, OP_MUL, 1, 0, 64},
    {SCENERY_DAY_LIGHT, ENV, is_day, "SkySunColorIntensity", NULL, OP_MUL, 1, 0, 256},
    // Night light: the moon's and the sky's light at night. Darker nights also darken the fog, which otherwise glows
    // grey against a black landscape.
    {SCENERY_NIGHT_LIGHT, ENV, is_night, "BgDifIntensity", NULL, OP_MUL, 1, 0, 64},
    {SCENERY_NIGHT_LIGHT, ENV, is_night, "AmbientScale", NULL, OP_MUL, 1, 0, 64},
    {SCENERY_NIGHT_LIGHT, ENV, is_night, "SkySunColorIntensity", NULL, OP_MUL, 1, 0, 256},
    {SCENERY_NIGHT_LIGHT, ENV, is_night, "FogColor", "RGB", OP_MUL, 1, 0, 64},
    {SCENERY_NIGHT_LIGHT, ENV, is_night, "YFogColor", "RGB", OP_MUL, 1, 0, 64},
    // Cave light: the cave's light colour; the fog darkens with it.
    {SCENERY_CAVE_LIGHT, CAVE, NULL, "FeatureColor", "RGB", OP_MUL, 1, 0, 64},
    {SCENERY_CAVE_LIGHT, CAVE, NULL, "FogColor", "RGB", OP_MUL, 1, 0, 64},
    // Glow: the lights Link's gear gives off (the Radiant set's glow).
    {SCENERY_GLOW, LIGHT, NULL, "LightIntensity", NULL, OP_MUL, 1, 0, 1000},
    // Glow reach: how far those lights reach. EnvMaskRadius is the lit radius (3, 6 and 12 m for the Radiant set's
    // three levels); CenterDampLength, the falloff from the centre, grows with it so the light keeps its shape.
    {SCENERY_GLOW_REACH, LIGHT, NULL, "EnvMaskRadius", NULL, OP_MUL, 1, 0, 200},
    {SCENERY_GLOW_REACH, LIGHT, NULL, "CenterDampLength", NULL, OP_MUL, 1, 0, 200},
    // Clouds. Density and opacity scale the cloud layer's own numbers and their random ranges. The game draws a
    // cloud texture repeated BaseTexScale times, so bigger clouds divide it.
    {SCENERY_CLOUD_DENSITY, CW, NULL, "Density", NULL, OP_MUL, 1, 0, 16},
    {SCENERY_CLOUD_DENSITY, CW, NULL, "DensityMin", NULL, OP_MUL, 1, 0, 16},
    {SCENERY_CLOUD_DENSITY, CW, NULL, "DensityMax", NULL, OP_MUL, 1, 0, 16},
    {SCENERY_CLOUD_DENSITY, SKY, NULL, "SkyDensity", NULL, OP_MUL, 1, 0, 16},
    {SCENERY_CLOUD_OPACITY, CW, NULL, "AlphaMul", NULL, OP_MUL, 1, 0, 16},
    {SCENERY_CLOUD_OPACITY, CW, NULL, "AlphaMulMin", NULL, OP_MUL, 1, 0, 16},
    {SCENERY_CLOUD_OPACITY, CW, NULL, "AlphaMulMax", NULL, OP_MUL, 1, 0, 16},
    {SCENERY_CLOUD_OPACITY, CW, NULL, "AlphaMul_IsUseBase", NULL, OP_FALSE_IF_CHANGED, 1, NOLIM},
    {SCENERY_CLOUD_OPACITY, SKY, NULL, "SkyAlphaMul", NULL, OP_MUL, 1, 0, 16},
    {SCENERY_CLOUD_SIZE, CW, NULL, "BaseTexScale", NULL, OP_DIV, 1, NOLIM},
    {SCENERY_CLOUD_SIZE, CW, NULL, "BaseTexScaleMin", NULL, OP_DIV, 1, NOLIM},
    {SCENERY_CLOUD_SIZE, CW, NULL, "BaseTexScaleMax", NULL, OP_DIV, 1, NOLIM},
    {SCENERY_CLOUD_SIZE, PR, NULL, "BaseTexScale", NULL, OP_DIV, 1, NOLIM},
    {SCENERY_CLOUD_SIZE, PR, NULL, "BaseTexScaleMin", NULL, OP_DIV, 1, NOLIM},
    {SCENERY_CLOUD_SIZE, PR, NULL, "BaseTexScaleMax", NULL, OP_DIV, 1, NOLIM},
    {SCENERY_CLOUD_SIZE, SKY, NULL, "SkyBaseTexScale", NULL, OP_DIV, 1, NOLIM},
    {SCENERY_CLOUD_SPEED, PR, NULL, "ScrollSpd", NULL, OP_MUL, 1, NOLIM},
    {SCENERY_CLOUD_SPEED, PR, NULL, "WindVecAdd", NULL, OP_MUL, 1, NOLIM},
};

// The factor a rule applies; 1 when the setting leaves the value alone.
static float rule_factor(const Rule *r, const float f[SCENERY_COUNT]) {
    float k = f[r->setting];
    return r->power == 1 ? k : powf(k, r->power);
}

static int rule_active(const Rule *r, const float f[SCENERY_COUNT]) {
    switch (r->op) {
    case OP_ZERO_IF_OFF: return f[r->setting] == 0;
    case OP_FALSE_IF_CHANGED: return f[r->setting] != 1;
    case OP_DIV: return f[r->setting] != 1 && f[r->setting] > 0;
    default: return f[r->setting] != 1;
    }
}

// The cloud line: the cloud layers' height is raised so the clouds pass between the sky islands. SkyHeight in the
// cloud layers (a height above the surface level the game draws the layer at) is multiplied by HIGH_CLOUDS_K, up to
// HIGH_CLOUDS_MAX (a layer already above it stays as it is). The game stops drawing the main layer (PrequelCwCloud)
// beyond a distance, first straight overhead: on 1.4.3 a layer at 46000 left a disc of bare sky above the camera with
// polygonal edges and one at 40000 did not (issue #328, from the old factor of 7: 8000 became 56000). The tallest
// layer in the game and in ZGW is 10000 (SkyHeightMax of PrequelCwCloud/000_1), so 3.2 takes it to the limit and keeps
// every layer's spread between SkyHeightMin and SkyHeightMax; the limit catches a mod's taller layer.
#define HIGH_CLOUDS_K 3.2f
#define HIGH_CLOUDS_MAX 32000.0f

static int channel_hit(const char *want, const char *ch) {
    if (!want) return 0;
    if (!strcmp(want, "RGB")) return !strcmp(ch, "R") || !strcmp(ch, "G") || !strcmp(ch, "B");
    return !strcmp(want, ch);
}

typedef struct {
    Byml b;
    const char *member;
    const float *f;
    int changed, shared;
    // Containers already visited, with the key that led to each: a container reached again through another key is a
    // shared one (see the top of the file).
    uint32_t seen[512];
    const char *seen_key[512];
    int nseen;
} Walk;

// 1 when the container at off was not visited before; a shared container met under another key sets w->shared.
static int first_visit(Walk *w, uint32_t off, const char *key) {
    for (int i = 0; i < w->nseen; i++)
        if (w->seen[i] == off) {
            if ((w->seen_key[i] == NULL) != (key == NULL) || (key && strcmp(w->seen_key[i], key))) w->shared++;
            return 0;
        }
    if (w->nseen < (int)(sizeof w->seen / sizeof *w->seen)) {
        w->seen[w->nseen] = off;
        w->seen_key[w->nseen++] = key;
    }
    return 1;
}

static void apply_float(Walk *w, uint8_t *slot, const char *key, const char *parent) {
    float v;
    memcpy(&v, slot, 4);
    float was = v;
    for (size_t i = 0; i < sizeof rules / sizeof *rules; i++) {
        const Rule *r = &rules[i];
        if (r->op == OP_FALSE_IF_CHANGED || !rule_active(r, w->f) || !strstr(w->member, r->member)) continue;
        if (r->when && !r->when(w->member)) continue;
        int hit = r->channel ? parent && !strcmp(r->key, parent) && channel_hit(r->channel, key)
                             : !parent && !strcmp(r->key, key);
        if (!hit) continue;
        float k = rule_factor(r, w->f);
        if (r->op == OP_ZERO_IF_OFF) v = 0;
        else if (r->op == OP_DIV) v /= k;
        else v *= k;
        if (v < r->min) v = r->min;
        if (v > r->max) v = r->max;
    }
    // Raised clouds: the cloud layers' heights, top-level keys of the cloud tables.
    if (w->f[SCENERY_CLOUD_HIGH] != 0 && !parent && (strstr(w->member, CW) || strstr(w->member, SKY)) &&
        (!strcmp(key, "SkyHeight") || !strcmp(key, "SkyHeightMin") || !strcmp(key, "SkyHeightMax")))
        v = fminf(v * HIGH_CLOUDS_K, fmaxf(v, HIGH_CLOUDS_MAX));
    if (v != was) {
        memcpy(slot, &v, 4);
        w->changed++;
    }
}

static void apply_bool(Walk *w, uint8_t *slot, const char *key, const char *parent) {
    if (parent) return;
    for (size_t i = 0; i < sizeof rules / sizeof *rules; i++) {
        const Rule *r = &rules[i];
        if (r->op != OP_FALSE_IF_CHANGED || !rule_active(r, w->f) || strcmp(r->key, key) ||
            !strstr(w->member, r->member))
            continue;
        uint32_t v = rd32(slot);
        if (v) {
            v = 0;
            memcpy(slot, &v, 4);
            w->changed++;
        }
    }
}

// The dict at off; parent is the key it sits under in its own parent dict (NULL at the top), so a colour dict's R,
// G, B and A know which colour they are. Only the top level and colour dicts one level down are changed; deeper
// tables (a climate's lists, an array of cloud patterns) are walked for nothing else.
static void walk_dict(Walk *w, uint32_t off, const char *parent, int depth) {
    Byml *b = &w->b;
    size_t count = rd24(b->p + off + 1), at = off + 4;
    if (count > (b->n - at) / 8 || depth > 3) return;
    for (size_t i = 0; i < count; i++) {
        uint8_t *e = b->p + at + i * 8;
        const char *key = key_at(b, rd24(e));
        if (!key) return;
        uint8_t type = e[3];
        if (type == T_FLOAT) apply_float(w, e + 4, key, parent);
        else if (type == T_BOOL) apply_bool(w, e + 4, key, parent);
        else if (type == T_DICT && depth == 0) {
            uint32_t child = rd32(e + 4);
            if (container_ok(b, child) && b->p[child] == T_DICT && first_visit(w, child, key))
                walk_dict(w, child, key, depth + 1);
        }
    }
}

// One BYML member: the settings applied in place. The number of values changed; -1 when it is not a BYML v7 table
// with a dict at the root (left as it is).
int scenery_patch_byml(uint8_t *p, size_t n, const char *member, const float f[SCENERY_COUNT], int *shared) {
    if (n < 16 || memcmp(p, "YB", 2) || (p[2] | p[3] << 8) < 2 || (p[2] | p[3] << 8) > 7) return -1;
    Walk *w = calloc(1, sizeof *w);
    if (!w) return -1;
    w->b = (Byml){p, n, rd32(p + 4)};
    w->member = member;
    w->f = f;
    uint32_t root = rd32(p + 12);
    int r = -1;
    if (container_ok(&w->b, root) && p[root] == T_DICT) {
        walk_dict(w, root, NULL, 0);
        r = w->changed;
        if (shared) *shared += w->shared;
    }
    free(w);
    return r;
}

// ---- sky biomes
//
// Bootup's Ecosystem/Sky.ecocat.byml and Ground.ecocat.byml list the game's areas (an array of dicts, one per area,
// with AreaNumber and the Climate the area's weather and palettes come from). Ecosystem/FieldMapArea/Sky.beco and
// Ground.beco map the world from above to those area numbers. The sky's map has areas of its own, numbered close to
// but not the same as the land's, so the land under a sky area is found by laying the two maps over each other.
// Most sky areas share ZonaiSkyClimate; with sky biomes each of those takes the climate of the land under most of it.
// The sky's other climates (Great Sky Island's, and the Hebra, Gerudo and frost skies) already follow the land and
// stay. The land's climate names are not in the sky table's strings, so the table gets a new string table at its end
// (the old one stays unused in the file) and every string value in it is renumbered.

#define ZONAI_SKY "ZonaiSkyClimate"
#define MAX_AREAS 512    // area numbers counted; the game's maps use about 110

// The string at index i of the BYML string table at offset t of p[0..n); NULL when out of range. *count, when given,
// is set to the table's size (0 when it is not a string table).
static const char *table_str(const uint8_t *p, size_t n, uint32_t t, size_t i, size_t *count) {
    if (count) *count = 0;
    if (t < 16 || t > n - 4 || (t & 3) || p[t] != T_KEYS) return NULL;
    size_t c = rd24(p + t + 1);
    if (c > (n - t - 4) / 4) return NULL;
    if (count) *count = c;
    if (i >= c) return NULL;
    uint32_t off = rd32(p + t + 4 + i * 4);
    if (off < 4 + c * 4 || off >= n - t) return NULL;
    const char *s = (const char *)p + t + off;
    return memchr(s, 0, n - t - off) ? s : NULL;
}

static int byml_head(const uint8_t *p, size_t n) {
    unsigned v = n >= 16 ? (unsigned)(p[2] | p[3] << 8) : 0;
    return n >= 16 && !memcmp(p, "YB", 2) && v >= 2 && v <= 7;
}

// One area of an ecocat table: its number and where its Climate string value sits in the file.
typedef struct {
    int area;
    uint32_t slot;   // offset of the Climate value (a string index)
} Area;

// The areas of ecocat table p[0..n): their count (at most cap), -1 when it is not an array of dicts.
static int ecocat_areas(const uint8_t *p, size_t n, Area *out, int cap) {
    if (!byml_head(p, n)) return -1;
    uint32_t keys = rd32(p + 4), root = rd32(p + 12);
    if (root < 16 || root > n - 4 || (root & 3) || p[root] != T_ARRAY) return -1;
    size_t count = rd24(p + root + 1), vals = root + 4 + ((count + 3) & ~(size_t)3);
    if (count > (n - root) / 5 || vals + count * 4 > n) return -1;
    int got = 0;
    for (size_t i = 0; i < count && got < cap; i++) {
        uint32_t d = rd32(p + vals + i * 4);
        if (p[root + 4 + i] != T_DICT || d < 16 || d > n - 4 || (d & 3) || p[d] != T_DICT) return -1;
        size_t m = rd24(p + d + 1);
        if (m > (n - d - 4) / 8) return -1;
        int area = -1;
        uint32_t slot = 0;
        for (size_t k = 0; k < m; k++) {
            const uint8_t *e = p + d + 4 + k * 8;
            const char *key = table_str(p, n, keys, rd24(e), NULL);
            if (!key) return -1;
            if (!strcmp(key, "AreaNumber") && (e[3] == 0xd1 || e[3] == 0xd3)) area = (int)rd32(e + 4);
            if (!strcmp(key, "Climate") && e[3] == T_STR) slot = (uint32_t)(d + 4 + k * 8 + 4);
        }
        if (area >= 0 && area < MAX_AREAS && slot) out[got++] = (Area){area, slot};
    }
    return got;
}

// An area map (.beco): magic 0x00112233, the number of rows, a divisor, padding, then per row the offset of its
// first segment in 2-byte units from the end of that list; a segment is {u16 area number, u16 length}, left to right.
typedef struct {
    const uint8_t *p;
    size_t n, data;
    uint32_t rows;
} Beco;

static int beco_open(Beco *b, const uint8_t *p, size_t n) {
    if (n < 16 || rd32(p) != 0x00112233) return 0;
    b->p = p, b->n = n, b->rows = rd32(p + 4);
    if (!b->rows || b->rows > (n - 16) / 4) return 0;
    b->data = 16 + (size_t)b->rows * 4;
    for (uint32_t r = 0; r < b->rows; r++)
        if (b->data + (size_t)rd32(p + 16 + r * 4) * 2 > n) return 0;
    return 1;
}

// Row r's segments: [*at, *end) in steps of 4 bytes.
static void beco_row(const Beco *b, uint32_t r, size_t *at, size_t *end) {
    *at = b->data + (size_t)rd32(b->p + 16 + r * 4) * 2;
    *end = r + 1 < b->rows ? b->data + (size_t)rd32(b->p + 16 + (r + 1) * 4) * 2 : b->n;
    if (*end < *at) *end = *at;
}

// cells[s * MAX_AREAS + g]: how much of sky area s lies over land area g.
static void beco_overlap(const Beco *sky, const Beco *ground, uint32_t *cells) {
    uint32_t rows = sky->rows < ground->rows ? sky->rows : ground->rows;
    for (uint32_t r = 0; r < rows; r++) {
        size_t a, ae, g, ge;
        beco_row(sky, r, &a, &ae);
        beco_row(ground, r, &g, &ge);
        unsigned la = 0, lg = 0, va = 0, vg = 0;
        for (;;) {
            if (!la) {
                if (a + 4 > ae) break;
                va = sky->p[a] | sky->p[a + 1] << 8, la = sky->p[a + 2] | sky->p[a + 3] << 8, a += 4;
                continue;
            }
            if (!lg) {
                if (g + 4 > ge) break;
                vg = ground->p[g] | ground->p[g + 1] << 8, lg = ground->p[g + 2] | ground->p[g + 3] << 8, g += 4;
                continue;
            }
            unsigned m = la < lg ? la : lg;
            if (va < MAX_AREAS && vg < MAX_AREAS) cells[va * MAX_AREAS + vg] += m;
            la -= m, lg -= m;
        }
    }
}

static int str_cmp(const void *a, const void *b) { return strcmp(*(const char *const *)a, *(const char *const *)b); }

// Every string value in the containers reached from off renumbered through map (old index -> new); each container once
// (seen, one bit per 4 bytes). 0 when a container is not an array or dict of BYML v2..v4 (the later versions' hash
// tables are not walked).
static int renumber(uint8_t *p, size_t n, uint32_t off, const uint32_t *map, size_t nmap, uint8_t *seen, int depth) {
    if (off < 16 || off > n - 4 || (off & 3) || depth > 32) return 0;
    if (seen[off / 32] & (1u << (off / 4 % 8))) return 1;
    seen[off / 32] |= (uint8_t)(1u << (off / 4 % 8));
    size_t count = rd24(p + off + 1);
    if (p[off] == T_ARRAY) {
        size_t vals = off + 4 + ((count + 3) & ~(size_t)3);
        if (count > n || vals + count * 4 > n) return 0;
        for (size_t i = 0; i < count; i++) {
            uint8_t t = p[off + 4 + i], *v = p + vals + i * 4;
            uint32_t x = rd32(v);
            if (t == T_STR) {
                if (x >= nmap) return 0;
                memcpy(v, &map[x], 4);
            } else if ((t == T_ARRAY || t == T_DICT) && !renumber(p, n, x, map, nmap, seen, depth + 1)) return 0;
            else if (t >= 0x20 && t < 0x30) return 0;
        }
        return 1;
    }
    if (p[off] != T_DICT || count > (n - off - 4) / 8) return 0;
    for (size_t i = 0; i < count; i++) {
        uint8_t *e = p + off + 4 + i * 8, t = e[3];
        uint32_t x = rd32(e + 4);
        if (t == T_STR) {
            if (x >= nmap) return 0;
            memcpy(e + 4, &map[x], 4);
        } else if ((t == T_ARRAY || t == T_DICT) && !renumber(p, n, x, map, nmap, seen, depth + 1)) return 0;
        else if (t >= 0x20 && t < 0x30) return 0;
    }
    return 1;
}

uint8_t *scenery_sky_biomes(const uint8_t *sky, size_t sky_n, const uint8_t *ground, size_t ground_n,
                            const uint8_t *sky_map, size_t sky_map_n, const uint8_t *ground_map, size_t ground_map_n,
                            size_t *out_n, int *changed) {
    *changed = 0;
    *out_n = 0;
    Beco bs, bg;
    if (!beco_open(&bs, sky_map, sky_map_n) || !beco_open(&bg, ground_map, ground_map_n)) return NULL;
    Area sa[MAX_AREAS], ga[MAX_AREAS];
    int ns = ecocat_areas(sky, sky_n, sa, MAX_AREAS), ng = ecocat_areas(ground, ground_n, ga, MAX_AREAS);
    if (ns <= 0 || ng <= 0) return NULL;
    uint32_t sky_strs = rd32(sky + 8), ground_strs = rd32(ground + 8);
    // The land's climate by area number.
    const char *land[MAX_AREAS] = {0};
    for (int i = 0; i < ng; i++) land[ga[i].area] = table_str(ground, ground_n, ground_strs, rd32(ground + ga[i].slot), NULL);
    uint32_t *cells = calloc((size_t)MAX_AREAS * MAX_AREAS, sizeof *cells);
    if (!cells) return NULL;
    beco_overlap(&bs, &bg, cells);
    // The climate each Zonai sky area takes: the land climate under more than half of the area's known land.
    const char *pick[MAX_AREAS] = {0};
    int picks = 0;
    for (int i = 0; i < ns; i++) {
        const char *now = table_str(sky, sky_n, sky_strs, rd32(sky + sa[i].slot), NULL);
        if (!now || strcmp(now, ZONAI_SKY)) continue;
        const uint32_t *row = cells + (size_t)sa[i].area * MAX_AREAS;
        uint64_t total = 0, best = 0;
        const char *best_name = NULL;
        for (int g = 0; g < MAX_AREAS; g++) {
            if (!row[g] || !land[g]) continue;
            total += row[g];
            uint64_t sum = 0;   // this climate's cells over every land area that has it
            for (int h = 0; h < MAX_AREAS; h++)
                if (row[h] && land[h] && !strcmp(land[h], land[g])) sum += row[h];
            if (sum > best) best = sum, best_name = land[g];
        }
        if (best_name && best * 2 > total) pick[i] = best_name, picks++;
    }
    free(cells);
    if (!picks) return NULL;
    // The new string table: the old strings and the picked names, sorted as BYML keeps them.
    size_t old_count = 0;
    table_str(sky, sky_n, sky_strs, 0, &old_count);
    if (!old_count) return NULL;
    const char **all = malloc((old_count + (size_t)picks) * sizeof *all);
    uint32_t *map = malloc(old_count * sizeof *map);
    uint8_t *out = NULL, *seen = NULL;
    if (!all || !map) goto fail;
    size_t total = 0;
    for (size_t i = 0; i < old_count; i++)
        if (!(all[total++] = table_str(sky, sky_n, sky_strs, i, NULL))) goto fail;
    for (int i = 0; i < ns; i++)
        if (pick[i]) all[total++] = pick[i];
    qsort(all, total, sizeof *all, str_cmp);
    size_t u = 0;   // duplicates out
    for (size_t i = 0; i < total; i++)
        if (!u || strcmp(all[u - 1], all[i])) all[u++] = all[i];
    total = u;
    size_t bytes = 0;
    for (size_t i = 0; i < total; i++) bytes += strlen(all[i]) + 1;
    size_t at = (sky_n + 3) & ~(size_t)3, head = 4 + (total + 1) * 4, size = (head + bytes + 3) & ~(size_t)3;
    if (total > 0xffffff || !(out = calloc(1, at + size)) || !(seen = calloc(1, at / 32 + 1))) goto fail;
    memcpy(out, sky, sky_n);
    uint8_t *t = out + at;
    t[0] = T_KEYS, t[1] = (uint8_t)total, t[2] = (uint8_t)(total >> 8), t[3] = (uint8_t)(total >> 16);
    uint32_t pos = (uint32_t)head;
    for (size_t i = 0; i <= total; i++) {
        memcpy(t + 4 + i * 4, &pos, 4);
        if (i < total) {
            size_t l = strlen(all[i]) + 1;
            memcpy(t + pos, all[i], l);
            pos += (uint32_t)l;
        }
    }
    // Old index -> new; then every string value renumbered and the picked climates written.
    for (size_t i = 0; i < old_count; i++) {
        const char *s = table_str(sky, sky_n, sky_strs, i, NULL);
        const char **hit = bsearch(&s, all, total, sizeof *all, str_cmp);
        if (!hit) goto fail;
        map[i] = (uint32_t)(hit - all);
    }
    if (!renumber(out, sky_n, rd32(sky + 12), map, old_count, seen, 0)) goto fail;
    for (int i = 0; i < ns; i++) {
        if (!pick[i]) continue;
        const char **hit = bsearch(&pick[i], all, total, sizeof *all, str_cmp);
        uint32_t x = (uint32_t)(hit - all);
        memcpy(out + sa[i].slot, &x, 4);
    }
    uint32_t table_at = (uint32_t)at;
    memcpy(out + 8, &table_at, 4);
    free(all);
    free(map);
    free(seen);
    *out_n = at + size;
    *changed = picks;
    return out;
fail:
    free(all);
    free(map);
    free(seen);
    free(out);
    return NULL;
}

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

// SARC: "SARC", u16 header size, u16 byte order mark 0xfeff, u32 file size, u32 data offset; then SFAT ("SFAT", u16
// header size, u16 node count, u32 hash key, nodes {u32 name hash, u32 attributes (bit 24: named; low 16 bits: name
// offset / 4 in SFNT), u32 start, u32 end} with start and end from the data offset), then SFNT ("SFNT", u16 header
// size, u16 0, then the names).
uint8_t *scenery_sarc_replace(const uint8_t *p, size_t n, const char *name, const uint8_t *data, size_t dn,
                              size_t *out_n) {
    if (n < 0x14 || memcmp(p, "SARC", 4) || rd16(p + 6) != 0xfeff) return NULL;
    size_t sfat = rd16(p + 4), doff = rd32(p + 12);
    if (sfat + 12 > n || memcmp(p + sfat, "SFAT", 4) || doff > n) return NULL;
    size_t count = rd16(p + sfat + 6), nodes = sfat + rd16(p + sfat + 4), sfnt = nodes + count * 16;
    if (sfnt + 8 > n || memcmp(p + sfnt, "SFNT", 4)) return NULL;
    size_t names = sfnt + rd16(p + sfnt + 4);
    for (size_t i = 0; i < count; i++) {
        const uint8_t *e = p + nodes + i * 16;
        uint32_t attr = rd32(e + 4);
        size_t at = names + (size_t)(attr & 0xffff) * 4;
        if (!(attr & 0x01000000) || at >= n || !memchr(p + at, 0, n - at) || strcmp((const char *)p + at, name)) continue;
        size_t start = (n + 127) & ~(size_t)127, end = start + dn;   // 128-byte aligned, like the game's own members
        if (end > 0xffffffffu) return NULL;
        uint8_t *o = calloc(1, end);
        if (!o) return NULL;
        memcpy(o, p, n);
        memcpy(o + start, data, dn);
        uint32_t s32 = (uint32_t)(start - doff), e32 = (uint32_t)(end - doff), size32 = (uint32_t)end;
        memcpy(o + nodes + i * 16 + 8, &s32, 4);
        memcpy(o + nodes + i * 16 + 12, &e32, 4);
        memcpy(o + 8, &size32, 4);
        *out_n = end;
        return o;
    }
    return NULL;
}

#ifndef SCENERY_NO_RUNTIME
// ---- the packs

float scenery_factor(int s) {
    const char *v = cfg_value(setting_names[s]);
    float pct = v && *v ? (float)atof(v) : scenery_is_switch(s) ? switch_default(s) : 100.0f;
    pct = scenery_clamp(s, pct);
    if (scenery_is_switch(s)) return pct;
    return pct / 100.0f;
}

static void factors(float f[SCENERY_COUNT]) {
    for (int i = 0; i < SCENERY_COUNT; i++) f[i] = scenery_factor(i);
}

// The settings that touch members of a pack whose paths contain any of `dirs`.
static int pack_active(const float f[SCENERY_COUNT], const char *const *dirs, size_t ndirs) {
    for (size_t i = 0; i < sizeof rules / sizeof *rules; i++)
        for (size_t d = 0; d < ndirs; d++)
            if (!strcmp(rules[i].member, dirs[d]) && rule_active(&rules[i], f)) return 1;
    if (f[SCENERY_CLOUD_HIGH] != 0)
        for (size_t d = 0; d < ndirs; d++)
            if (!strcmp(dirs[d], CW) || !strcmp(dirs[d], SKY)) return 1;
    return 0;
}

typedef struct {
    const float *f;
    const char *const *dirs;
    size_t ndirs;
    int members, changed, shared, odd;
    int sky;   // Bootup: sky biomes applies to its Ecosystem tables
} PackCtx;

static void member_patch(const char *name, const uint8_t *data, size_t size, void *ctx) {
    PackCtx *c = ctx;
    char path[512];
    snprintf(path, sizeof path, "/%s", name);   // rules match "/Dir/" anywhere in the path
    int ours = 0;
    for (size_t d = 0; d < c->ndirs && !ours; d++) ours = strstr(path, c->dirs[d]) != NULL;
    if (!ours) return;
    int n = scenery_patch_byml((uint8_t *)data, size, path, c->f, &c->shared);   // the caller's own buffer
    if (n < 0) c->odd++;
    else {
        c->members++;
        c->changed += n;
    }
}

static int pack_patch(uint8_t *raw, size_t size, void *ctx) {
    PackCtx *c = ctx;
    if (!sarc_each(raw, size, member_patch, c)) {
        rt_log("scenery: the pack is not a SARC archive; the game keeps its own");
        return 0;
    }
    if (c->changed || !c->sky)
        rt_log("scenery: %d values changed in %d tables%s", c->changed, c->members,
               c->odd ? " (some not BYML v7, left)" : "");
    if (c->shared) rt_log("scenery: %d shared values left as they were (one table uses them under two names)", c->shared);
    return c->changed > 0;
}

// The dictionaries of Pack/ZsDic.pack.zs. The game's packs name theirs by ID (most use pack.zsdic, Bootup another
// one); a mod may compress its copy without a dictionary, or with one but without writing the ID in the frame.
typedef struct {
    const uint8_t *at[8];
    size_t n[8];
    int count;
} Dicts;

static void dict_add(const char *name, const uint8_t *data, size_t size, void *ctx) {
    Dicts *d = ctx;
    if (strstr(name, ".zsdic") && d->count < 8) {
        d->at[d->count] = data;
        d->n[d->count++] = size;
    }
}

#define MAX_RAW (64u << 20)

// The bytes of zstd frame in[0..n) (malloc'd, *rn), with the dictionary of d its header names, or none; *used which
// one (-1 none). NULL when it is no such frame with a recorded size of at most MAX_RAW.
static uint8_t *unpack(const void *in, size_t n, const Dicts *d, size_t *rn, int *used) {
    unsigned long long size = ZSTD_getFrameContentSize(in, n);
    uint8_t *raw = size == ZSTD_CONTENTSIZE_UNKNOWN || size == ZSTD_CONTENTSIZE_ERROR || size > MAX_RAW
                       ? NULL
                       : malloc(size ? (size_t)size : 1);
    if (!raw) return NULL;
    unsigned id = ZSTD_getDictID_fromFrame(in, n);
    size_t got = 0;
    ZSTD_DCtx *dctx = ZSTD_createDCtx();
    for (int i = -1; dctx && i < d->count; i++) {   // -1: no dictionary
        if (i >= 0 && id && ZSTD_getDictID_fromDict(d->at[i], d->n[i]) != id) continue;
        if (i < 0 && id) continue;
        got = i < 0 ? ZSTD_decompressDCtx(dctx, raw, (size_t)size, in, n)
                    : ZSTD_decompress_usingDict(dctx, raw, (size_t)size, in, n, d->at[i], d->n[i]);
        if (!ZSTD_isError(got) && got == size) {
            *used = i;
            break;
        }
    }
    ZSTD_freeDCtx(dctx);
    if (ZSTD_isError(got) || got != size) {
        free(raw);
        return NULL;
    }
    *rn = (size_t)size;
    return raw;
}

// The area maps for sky biomes (scenery_area_maps), as served: zstd frames.
static const void *area_map_z[2];
static size_t area_map_n[2];

void scenery_area_maps(const void *sky, size_t sky_n, const void *ground, size_t ground_n) {
    area_map_z[0] = sky, area_map_n[0] = sky_n, area_map_z[1] = ground, area_map_n[1] = ground_n;
}

typedef struct {
    const uint8_t *at[2];
    size_t n[2];
} Tables;

static void ecocat_find(const char *name, const uint8_t *data, size_t size, void *ctx) {
    Tables *t = ctx;
    if (!strcmp(name, "Ecosystem/Sky.ecocat.byml")) t->at[0] = data, t->n[0] = size;
    if (!strcmp(name, "Ecosystem/Ground.ecocat.byml")) t->at[1] = data, t->n[1] = size;
}

// Sky biomes on the unpacked Bootup pack *raw: a new pack in its place (the old one freed) when sky areas changed.
// 1 when it did.
static int sky_biomes_apply(uint8_t **raw, size_t *rn, const Dicts *d) {
    Tables t = {0};
    if (!sarc_each(*raw, *rn, ecocat_find, &t) || !t.at[0] || !t.at[1]) {
        rt_log("scenery: sky biomes: Bootup has no Ecosystem/Sky.ecocat.byml and Ground.ecocat.byml; skies stay");
        return 0;
    }
    size_t mn[2] = {0, 0};
    uint8_t *maps[2] = {NULL, NULL};
    int used, changed = 0;
    for (int i = 0; i < 2; i++)
        maps[i] = area_map_z[i] ? unpack(area_map_z[i], area_map_n[i], d, &mn[i], &used) : NULL;
    size_t sky_n = 0, pack_n = 0;
    uint8_t *sky = maps[0] && maps[1] ? scenery_sky_biomes(t.at[0], t.n[0], t.at[1], t.n[1], maps[0], mn[0], maps[1],
                                                           mn[1], &sky_n, &changed)
                                      : NULL;
    uint8_t *pack = sky ? scenery_sarc_replace(*raw, *rn, "Ecosystem/Sky.ecocat.byml", sky, sky_n, &pack_n) : NULL;
    if (!maps[0] || !maps[1]) rt_log("scenery: sky biomes: cannot read Ecosystem/FieldMapArea/*.beco.zs; skies stay");
    else if (!sky) rt_log("scenery: sky biomes: no sky area to change (or the tables are not what they should be)");
    else if (!pack) rt_log("scenery: sky biomes: cannot rebuild Bootup; skies stay");
    else
        rt_log("scenery: sky biomes: %d sky areas take the climate of the land below (Sky.ecocat %zu -> %zu bytes)",
               changed, t.n[0], sky_n);
    free(maps[0]);
    free(maps[1]);
    free(sky);
    if (!pack) return 0;
    free(*raw);
    *raw = pack;
    *rn = pack_n;
    return 1;
}

// Unpacks a pack, patch(&raw, &rn, dictionaries, ctx) changes it (it may put a new buffer in raw) and packs it again
// the way it came: with the same dictionary, or none. what starts each log line.
static int repack_with(const char *what, const void *in, size_t n, const void *zsdic, size_t zsdic_n, void **out,
                       size_t *out_n, int (*patch)(uint8_t **raw, size_t *rn, const Dicts *d, void *ctx), void *ctx) {
    int ok = 0, used = -1;   // the dictionary the frame decompressed with; -1 none
    uint8_t *dics = NULL, *raw = NULL;
    void *z = NULL;
    Dicts d = {0};
    size_t rn = 0;
    unsigned long long dn = ZSTD_getFrameContentSize(zsdic, zsdic_n);
    if (dn == ZSTD_CONTENTSIZE_UNKNOWN || dn == ZSTD_CONTENTSIZE_ERROR || dn > MAX_RAW || !(dics = malloc((size_t)dn)) ||
        ZSTD_decompress(dics, (size_t)dn, zsdic, zsdic_n) != dn || !sarc_each(dics, (size_t)dn, dict_add, &d)) {
        rt_log("%s: cannot read Pack/ZsDic.pack.zs", what);
        goto done;
    }
    if (!(raw = unpack(in, n, &d, &rn, &used))) {
        rt_log("%s: cannot unpack it (a zstd frame with a size, dictionary %u)", what, ZSTD_getDictID_fromFrame(in, n));
        goto done;
    }
    rt_log("%s", what);
    if (!patch(&raw, &rn, &d, ctx)) goto done;
    size_t cap = ZSTD_compressBound(rn), zn = 0;
    ZSTD_CCtx *cctx = ZSTD_createCCtx();
    if (cctx && (z = malloc(cap)))
        // Level 1: local overlay written to profile/ at start and decompressed seconds later.
        zn = used < 0 ? ZSTD_compressCCtx(cctx, z, cap, raw, rn, 1)
                      : ZSTD_compress_usingDict(cctx, z, cap, raw, rn, d.at[used], d.n[used], 1);
    ZSTD_freeCCtx(cctx);
    if (!z || !zn || ZSTD_isError(zn)) goto done;
    *out = z;
    *out_n = zn;
    z = NULL;
    ok = 1;
done:
    free(z);
    free(raw);
    free(dics);
    return ok;
}

// The scenery patch of a pack: the PackCtx edits, and sky biomes when it is Bootup.
static int scenery_patch(uint8_t **raw, size_t *rn, const Dicts *d, void *ctx) {
    PackCtx *c = ctx;
    int patched = pack_patch(*raw, *rn, c);
    if (c->sky && sky_biomes_apply(raw, rn, d)) patched = 1;
    return patched;
}

static int repack(const char *what, const void *in, size_t n, const void *zsdic, size_t zsdic_n, void **out,
                  size_t *out_n, PackCtx *ctx) {
    char tag[160];
    snprintf(tag, sizeof tag, "scenery: %s", what);
    return repack_with(tag, in, n, zsdic, zsdic_n, out, out_n, scenery_patch, ctx);
}

// pack_zs_rewrite's patch: the caller's, on the SARC archive in place.
typedef struct {
    int (*patch)(uint8_t *raw, size_t size, void *ctx);
    void *ctx;
} Rewrite;

static int rewrite_patch(uint8_t **raw, size_t *rn, const Dicts *d, void *ctx) {
    (void)d;
    Rewrite *r = ctx;
    return r->patch(*raw, *rn, r->ctx);
}

int pack_zs_rewrite(const char *what, const void *in, size_t n, const void *zsdic, size_t zsdic_n, void **out,
                    size_t *out_n, int (*patch)(uint8_t *raw, size_t size, void *ctx), void *ctx) {
    Rewrite r = {patch, ctx};
    *out = NULL;
    return repack_with(what, in, n, zsdic, zsdic_n, out, out_n, rewrite_patch, &r);
}

// pack_zs_replace's patch: each member at the end, one after the other.
typedef struct { const PackMember *members; int count; } Replace;

static int replace_patch(uint8_t **raw, size_t *rn, const Dicts *d, void *ctx) {
    (void)d;
    const Replace *r = ctx;
    for (int i = 0; i < r->count; i++) {
        const PackMember *m = &r->members[i];
        size_t size;
        uint8_t *pack = scenery_sarc_replace(*raw, *rn, m->name, m->data, m->n, &size);
        if (!pack) {
            rt_log("  it has no %s; left as it is", m->name);
            return 0;
        }
        free(*raw);
        *raw = pack;
        *rn = size;
    }
    return 1;
}

int pack_zs_replace(const char *what, const void *in, size_t n, const void *zsdic, size_t zsdic_n, void **out,
                    size_t *out_n, const PackMember *members, int count) {
    Replace r = {members, count};
    *out = NULL;
    return repack_with(what, in, n, zsdic, zsdic_n, out, out_n, replace_patch, &r);
}

// zs_rewrite's patch: the caller's, which may put a new buffer in raw.
typedef struct {
    int (*patch)(uint8_t **raw, size_t *size, void *ctx);
    void *ctx;
} Regrow;

static int regrow_patch(uint8_t **raw, size_t *rn, const Dicts *d, void *ctx) {
    (void)d;
    Regrow *r = ctx;
    return r->patch(raw, rn, r->ctx);
}

int zs_rewrite(const char *what, const void *in, size_t n, const void *zsdic, size_t zsdic_n, void **out,
               size_t *out_n, int (*patch)(uint8_t **raw, size_t *size, void *ctx), void *ctx) {
    Regrow r = {patch, ctx};
    *out = NULL;
    return repack_with(what, in, n, zsdic, zsdic_n, out, out_n, regrow_patch, &r);
}

// sky: the pack is Bootup, where sky biomes applies too.
static int build(const char *what, const char *const *dirs, size_t ndirs, int sky, const void *in, size_t n,
                 const void *zsdic, size_t zsdic_n, void **out, size_t *out_n) {
    float f[SCENERY_COUNT];
    factors(f);
    *out = NULL;
    sky = sky && f[SCENERY_SKY_BIOMES] != 0;
    if (!pack_active(f, dirs, ndirs) && !sky) return 0;
    if (!in) return 1;   // rom_made.c asks whether the pack is needed before reading it
    PackCtx c = {f, dirs, ndirs, 0, 0, 0, 0, sky};
    return repack(what, in, n, zsdic, zsdic_n, out, out_n, &c);
}

int scenery_env_build(const void *in, size_t n, const void *zsdic, size_t zsdic_n, void **out, size_t *out_n) {
    static const char *const dirs[] = {ENV};
    return build("open-world palettes", dirs, 1, 0, in, n, zsdic, zsdic_n, out, out_n);
}

int scenery_cave_build(const void *in, size_t n, const void *zsdic, size_t zsdic_n, void **out, size_t *out_n) {
    static const char *const dirs[] = {CAVE};
    return build("cave palettes", dirs, 1, 0, in, n, zsdic, zsdic_n, out, out_n);
}

// 1 when sky biomes is on: rom_made.c then reads the area maps and sizes the grown pack's resources (rom_sizes.c rom_sizes_build).
int scenery_sky_biomes_on(void) { return scenery_factor(SCENERY_SKY_BIOMES) != 0; }

int scenery_bootup_build(const void *in, size_t n, const void *zsdic, size_t zsdic_n, void **out, size_t *out_n) {
    static const char *const dirs[] = {CW, PR, SKY, INDOOR, STATIC};
    return build("clouds, sky fog, indoor palettes and sky biomes", dirs, 5, 1, in, n, zsdic, zsdic_n, out, out_n);
}

int scenery_player_build(const void *in, size_t n, const void *zsdic, size_t zsdic_n, void **out, size_t *out_n) {
    static const char *const dirs[] = {LIGHT};
    return build("Link's gear lights", dirs, 1, 0, in, n, zsdic, zsdic_n, out, out_n);
}
#endif
