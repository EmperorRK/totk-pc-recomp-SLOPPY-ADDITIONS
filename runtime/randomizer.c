// The actor randomizer. It works on the game's placement files (Banc/MainField and Banc/MinusField, *.bcett.byml), not on
// the running game: at start rom_made.c reads them (a mod's copy first), this file draws a replacement for each actor
// that may change, and the game loads the changed copies as its own. The save stays the game's: a defeated or picked up
// actor is remembered by its Hash, which never changes here.
//
// The draw: every kind of actor has a pool of the names the same files place, at least MIN_PLACED times each, so one-off
// (quest, unique) actors neither move nor get lost. A name's chance grows with the square root of how often the game places it:
// common enemies stay common without being nearly all of them. The pick depends on the seed and the actor's Hash alone, so a place
// has the same enemy at every start until the seed changes.
//
// What is left alone, so the story and its fights work: everything outside the two overworld maps (shrines, dungeons, boss
// arenas), actors with a Name (events find them by it) or a Presence flag (quests switch them), actors that other actors link to or that a
// logic file controls, with two exceptions that were checked: the members of ordinary enemy camps (only
// EnemyCampNormal.metaai counts them) and the bosses of the three boss spot logics, and actors whose own settings are not on the
// lists below. Special variants of an enemy (lookouts, riders, ambushes, armies, story bosses) are neither changed nor drawn.
#include "randomizer.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "gamefile.h"

unsigned randomizer_switches(uint32_t *seed) {
    static const char *const keys[] = {"TOTK_RANDOM_ENEMIES", "TOTK_RANDOM_BOSSES", "TOTK_RANDOM_ITEMS", "TOTK_RANDOM_WEAPONS",
                                       "TOTK_RANDOM_SIZES"};
    unsigned on = 0;
    for (int i = 0; i < 5; i++) on |= cfg_bool(keys[i]) ? 1u << i : 0;
    *seed = (uint32_t)cfg_int("TOTK_RANDOM_SEED");
    return on;
}

enum { C_NONE, C_GROUND, C_CAMP, C_FLY, C_BOSS, C_PLANT, C_FRUIT, C_LOOT, C_SWORD, C_LSWORD, C_SPEAR, C_SHIELD, C_BOW, CLASSES };
enum { MIN_PLACED = 3, NAME_CAP = 48, POOL_CAP = 256 };

typedef struct { char name[NAME_CAP]; uint32_t count, upto; } Pooled;   // upto: the weights up to and with this one
struct RandPools {
    Pooled item[CLASSES][POOL_CAP];
    int n[CLASSES], lock;
};

static int starts(const char *s, const char *with) { return !strncmp(s, with, strlen(with)); }
static int has_any(const char *s, const char *const *words) {
    for (; *words; words++)
        if (strstr(s, *words)) return 1;
    return 0;
}

static int digits(const char *s, int n) {
    for (int i = 0; i < n; i++)
        if (s[i] < '0' || s[i] > '9') return 0;
    return !s[n];
}

static int class_of(const char *g) {
    if (strlen(g) >= NAME_CAP) return C_NONE;
    if (starts(g, "Enemy_")) {
        static const char *const special[] = {"Dummy", "Pop", "Lookout", "Ambush", "Cliff", "TreeHouse", "Rider", "Fort",
                                              "Beginning", "Uncleared", "KeyCrystal", "Army", "Boss", "Long", "NoSleep", "Sniper",
                                              "Respawn", "Canyon", "Defense", "NoOrder", "Swarm", "Baby", "Wander", "Sky", NULL};
        static const char *const ground[] = {"Bokoblin_", "Moriblin_", "Lizalfos_", "Zonau_Robot_", "Zombie_", "Wizzrobe_",
                                             "Chuchu_", "Golem_Little", NULL};
        static const char *const boss[] = {"Giant_", "Golem_", "Mogurudo_", "Lynel_", NULL};
        static const char *const rank[] = {"Junior", "Middle", "Senior", "Dark", "Fire", "Ice", NULL};
        if (has_any(g, special)) return C_NONE;
        const char *k = g + 6;
        int day = strstr(k, "_AllDay") != NULL;   // the others of these kinds are gone by day
        if (strstr(k, "_Bone") && (!day || starts(k, "Giant"))) return C_NONE;
        for (int i = 0; ground[i]; i++)
            if (starts(k, ground[i])) return C_GROUND;
        if (starts(k, "Keese_")) return day ? C_FLY : C_NONE;
        if (starts(k, "Toby_")) return C_FLY;
        for (int i = 0; boss[i]; i++)
            if (starts(k, boss[i]))
                for (int r = 0; rank[r]; r++)
                    if (!strcmp(k + strlen(boss[i]), rank[r])) return C_BOSS;
        return C_NONE;
    }
    if (starts(g, "Weapon_")) {
        static const struct { const char *kind; int c; } kinds[] = {
            {"Sword_", C_SWORD}, {"Lsword_", C_LSWORD}, {"Spear_", C_SPEAR}, {"Shield_", C_SHIELD}, {"Bow_", C_BOW}};
        for (int i = 0; i < 5; i++)
            if (starts(g + 7, kinds[i].kind) && digits(g + 7 + strlen(kinds[i].kind), 3)) return kinds[i].c;
        return C_NONE;
    }
    if (starts(g, "Item_")) {
        size_t n = strlen(g);
        int letter = n > 2 && g[n - 2] == '_' && g[n - 1] >= 'A' && g[n - 1] <= 'Z';
        if (letter && (starts(g, "Item_Mushroom_") || starts(g, "Item_Plant_"))) return C_PLANT;
        if (letter && starts(g, "Item_Fruit_")) return C_FRUIT;
        if (starts(g, "Item_Ore_") || starts(g, "Item_Enemy_")) return C_LOOT;
        return C_NONE;
    }
    if (starts(g, "Obj_ArrowBundle") || starts(g, "PutRupee") || starts(g, "BombFruit") || starts(g, "LightBall_")) return C_LOOT;
    return C_NONE;
}

static int in_camps(const char *g) {   // the families the game's own camps are made of
    return class_of(g) == C_GROUND && (starts(g, "Enemy_Bokoblin_") || starts(g, "Enemy_Moriblin_") || starts(g, "Enemy_Lizalfos_"));
}

// ---- one placement file

typedef struct {
    uint64_t hash;
    uint32_t dict;       // the actor's dictionary, and where its offset stands in the Actors array
    uint32_t slot;
    const char *name;    // its Gyaml
    int cls;             // of the actor itself
    int linked, held;    // links other than a camp's own; in an AI group
    int camp, spot;      // that group is an ordinary camp's; a boss spot's
} Placed;

typedef struct {
    Byml b;
    int key[14];
    Placed *a;
    uint32_t n;
    uint32_t *bucket, mask;   // actor index + 1 by hash
} File;
enum { K_ACTORS, K_GYAML, K_HASH, K_DYNAMIC, K_SCALE, K_LINKS, K_PRESENCE, K_NAME, K_WATER, K_DST, K_REFERENCE, K_REFERENCES, K_AIGROUPS, K_ROTATE };
static const char *const key_names[14] = {"Actors", "Gyaml", "Hash", "Dynamic", "Scale", "Links", "Presence", "Name", "IsInWater",
                                          "Dst", "Reference", "References", "AiGroups", "Rotate"};

// The count of the node at off when it is of type and all in the file (entry: bytes per entry behind the head), else 0
static uint32_t node(const Byml *b, uint32_t off, uint8_t type, uint32_t entry) {
    if (off < 16 || off > b->n - 4 || b->p[off] != type) return 0;
    uint32_t n = u24le(b->p + off + 1);
    uint64_t need = type == BY_ARRAY ? ((n + 3ull) & ~3ull) + 4ull * n : (uint64_t)n * entry;
    return off + 4 + need <= b->n ? n : 0;
}

// The entry of key k in the dictionary at off: its 8 bytes, or NULL
static const uint8_t *dict_at(const File *f, uint32_t off, int k) {
    uint32_t n = node(&f->b, off, BY_DICT, 8);
    if (k < 0) return NULL;
    for (uint32_t i = 0; i < n; i++) {
        const uint8_t *e = f->b.p + off + 4 + i * 8;
        if (u24le(e) == (uint32_t)k) return e;
    }
    return NULL;
}

static const char *text_of(const File *f, const uint8_t *e) {
    return e && e[3] == BY_STR ? byml_table(&f->b, f->b.strings, u32le(e + 4)) : NULL;
}

static uint64_t hash_of(const File *f, const uint8_t *e) {   // 64-bit values stand elsewhere in the file
    if (!e) return 0;
    uint32_t v = u32le(e + 4);
    if (e[3] == 0xd4 || e[3] == 0xd5) return v <= f->b.n - 8 ? u32le(f->b.p + v) | (uint64_t)u32le(f->b.p + v + 4) << 32 : 0;
    return e[3] == BY_INT || e[3] == BY_UINT ? v : 0;
}

static Placed *by_hash(const File *f, uint64_t hash) {
    if (!hash) return NULL;
    for (uint32_t i = (uint32_t)(hash ^ hash >> 32) & f->mask;; i = (i + 1) & f->mask) {
        if (!f->bucket[i]) return NULL;
        if (f->a[f->bucket[i] - 1].hash == hash) return &f->a[f->bucket[i] - 1];
    }
}

// An actor's custom values that say nothing about its part in an event
static int plain_value(const char *key) {
    static const char *const ok[] = {
        "BancPath", "Role", "IsLevelSensorTarget", "IsSoundAlarmOnDiscoverBattleTarget", "IsNotSleepAtNightForSomeTimeAfterCreate",
        "Life_BossLifeGaugeSubtitle", "GolemSleepType", "GiantRoamType", "PlacementNormal", "PlacementMotion_MotionType",
        "MimicTexture", "IsEnableComponentCorrection", "IsCreateOnSurface", "NestUser_ChangeDefaultTerritoryToCustomKeyName", NULL};
    static const char *const also[] = {"EquipmentUser_", "Equipment_Attachment", "Drop__", "EnemyCamp", "IsEnemyCampWeapon",
                                       "WeakPointUser_WeakPointActorAttachBoneName", "DAC_ElementActorName_", NULL};
    for (int i = 0; ok[i]; i++)
        if (!strcmp(key, ok[i])) return 1;
    for (int i = 0; also[i]; i++)
        if (starts(key, also[i])) return 1;
    return 0;
}

static void file_close(File *f) {
    free(f->a);
    free(f->bucket);
    f->a = NULL, f->bucket = NULL;
}

// Reads the actors and what holds them. 0 for a file this code does not take.
static int file_open(File *f, const uint8_t *p, size_t n) {
    memset(f, 0, sizeof *f);
    if (n > (64u << 20) || !byml_open(&f->b, p, n) || f->b.big) return 0;
    for (int k = 0; k < 14; k++) f->key[k] = -1;
    uint32_t keys = node(&f->b, f->b.keys, BY_TABLE, 4);
    for (uint32_t i = 0; i < keys; i++) {
        const char *s = byml_table(&f->b, f->b.keys, i);
        for (int k = 0; s && k < 14; k++)
            if (!strcmp(s, key_names[k])) f->key[k] = (int)i;
    }
    const uint8_t *e = dict_at(f, f->b.root, f->key[K_ACTORS]);
    if (!e || e[3] != BY_ARRAY || f->key[K_GYAML] < 0) return 0;
    uint32_t at = u32le(e + 4);
    f->n = node(&f->b, at, BY_ARRAY, 0);
    f->mask = 15;
    while (f->mask < f->n * 2) f->mask = f->mask * 2 + 1;
    f->a = calloc(f->n + 1, sizeof *f->a);
    f->bucket = calloc((size_t)f->mask + 1, sizeof *f->bucket);
    if (!f->n || !f->a || !f->bucket) return file_close(f), 0;
    uint32_t values = at + 4 + ((f->n + 3) & ~3u);
    for (uint32_t i = 0; i < f->n; i++) {
        Placed *a = &f->a[i];
        a->slot = values + 4 * i;
        a->dict = p[at + 4 + i] == BY_DICT ? u32le(p + a->slot) : 0;
        if (!a->dict) continue;
        a->name = text_of(f, dict_at(f, a->dict, f->key[K_GYAML]));
        a->cls = a->name ? class_of(a->name) : C_NONE;
        a->hash = hash_of(f, dict_at(f, a->dict, f->key[K_HASH]));
        if (!a->hash) continue;
        uint32_t h = (uint32_t)(a->hash ^ a->hash >> 32) & f->mask;
        while (f->bucket[h]) h = (h + 1) & f->mask;
        f->bucket[h] = i + 1;
    }
    for (uint32_t i = 0; i < f->n; i++) {
        const uint8_t *l = f->a[i].dict ? dict_at(f, f->a[i].dict, f->key[K_LINKS]) : NULL;
        uint32_t links = l && l[3] == BY_ARRAY ? u32le(l + 4) : 0, count = node(&f->b, links, BY_ARRAY, 0);
        for (uint32_t k = 0; k < count; k++) {
            uint8_t t;
            uint32_t v;
            if (!byml_at(&f->b, links, k, &t, &v) || t != BY_DICT) continue;
            const char *name = text_of(f, dict_at(f, v, f->key[K_NAME]));
            int camp = name && (!strcmp(name, "RespawnFlagSyncLink") || !strcmp(name, "TerritoryCenter") ||
                                !strcmp(name, "TerritoryShapeOffset"));
            Placed *to = by_hash(f, hash_of(f, dict_at(f, v, f->key[K_DST])));
            if (camp) continue;
            f->a[i].linked = 1;
            if (to) to->linked = 1;
        }
    }
    e = dict_at(f, f->b.root, f->key[K_AIGROUPS]);
    uint32_t groups = e && e[3] == BY_ARRAY ? u32le(e + 4) : 0, ng = node(&f->b, groups, BY_ARRAY, 0);
    for (uint32_t g = 0; g < ng; g++) {
        uint8_t t;
        uint32_t v;
        if (!byml_at(&f->b, groups, g, &t, &v) || t != BY_DICT) continue;
        const char *logic = byml_str(&f->b, v, "Logic"), *meta = byml_str(&f->b, v, "Meta");
        const char *which = logic ? logic : meta ? meta : "";
        int camp = strstr(which, "EnemyCampNormal.metaai") != NULL;
        int spot = strstr(which, "SetEnemySpot_Golem_") || strstr(which, "SetEnemySpot_Giant_") || strstr(which, "SetEnemySpot_Mogurudo_");
        const uint8_t *r = dict_at(f, v, f->key[K_REFERENCES]);
        uint32_t refs = r && r[3] == BY_ARRAY ? u32le(r + 4) : 0, nr = node(&f->b, refs, BY_ARRAY, 0);
        for (uint32_t k = 0; k < nr; k++) {
            if (!byml_at(&f->b, refs, k, &t, &v) || t != BY_DICT) continue;
            Placed *a = by_hash(f, hash_of(f, dict_at(f, v, f->key[K_REFERENCE])));
            if (a) a->held++, a->camp += camp, a->spot += spot;
        }
    }
    return 1;
}

// What of actor a may change: the class to draw its replacement from (*swap), whether its size may (*size), and whether its
// gear and contents may (*gear)
static void may_change(const File *f, const Placed *a, int *swap, int *size, int *gear) {
    *swap = C_NONE, *size = 0, *gear = 0;
    if (!a->dict || !a->name || dict_at(f, a->dict, f->key[K_NAME]) || dict_at(f, a->dict, f->key[K_PRESENCE])) return;
    const uint8_t *d = dict_at(f, a->dict, f->key[K_DYNAMIC]);
    uint32_t dyn = d && d[3] == BY_DICT ? u32le(d + 4) : 0, n = node(&f->b, dyn, BY_DICT, 8);
    for (uint32_t i = 0; i < n; i++) {
        const char *k = byml_table(&f->b, f->b.keys, u24le(f->b.p + dyn + 4 + i * 8));
        if (!k || !plain_value(k)) return;
    }
    int enemy = a->cls == C_GROUND || a->cls == C_FLY, wet = dict_at(f, a->dict, f->key[K_WATER]) != NULL;
    int camp = a->held && a->held == a->camp, spot = a->held && a->held == a->spot;
    if (enemy || a->cls == C_BOSS) {
        *gear = !a->linked && (!a->held || camp || spot);
        *size = *gear && !wet;
        if (*size && (a->cls == C_BOSS ? !camp : !spot)) *swap = !camp ? a->cls : in_camps(a->name) ? C_CAMP : C_NONE;
    } else if (a->cls && a->cls != C_LOOT) {   // loot is drawn for chests only: a wild bomb flower stays one
        if (a->linked || a->held || wet) return;
        *swap = a->cls;
        *size = a->cls == C_PLANT || a->cls == C_FRUIT;
    } else if (!starts(a->name, "Enemy_")) {
        *gear = !a->held;   // a chest or crate: what is in it
    }
}

// ---- the pools

RandPools *rand_pools_new(void) { return calloc(1, sizeof(RandPools)); }
void rand_pools_free(RandPools *p) { free(p); }

static void add(RandPools *p, int c, const char *name) {
    if (!c) return;
    int i = 0;
    while (i < p->n[c] && strcmp(p->item[c][i].name, name)) i++;
    if (i == POOL_CAP) return;
    if (i == p->n[c]) strcpy(p->item[c][p->n[c]++].name, name);
    p->item[c][i].count++;
}

int rand_collect(RandPools *p, const uint8_t *b, size_t n) {
    File f;
    if (!file_open(&f, b, n)) return 0;
    int any = 0;
    while (__atomic_exchange_n(&p->lock, 1, __ATOMIC_ACQUIRE)) {}
    for (uint32_t i = 0; i < f.n; i++) {
        const Placed *a = &f.a[i];
        int swap, size, gear;
        may_change(&f, a, &swap, &size, &gear);
        any |= swap || size;
        if (swap) add(p, a->cls, a->name);
        if (swap && in_camps(a->name)) add(p, C_CAMP, a->name);
        if (!gear) continue;
        const uint8_t *d = dict_at(&f, a->dict, f.key[K_DYNAMIC]);
        uint32_t dyn = d && d[3] == BY_DICT ? u32le(d + 4) : 0, nd = node(&f.b, dyn, BY_DICT, 8);
        for (uint32_t k = 0; k < nd; k++) {
            const uint8_t *e = f.b.p + dyn + 4 + k * 8;
            const char *v = text_of(&f, e);
            int c = v ? class_of(v) : C_NONE;
            if (c >= C_LOOT) add(p, c, v), any = 1;
        }
    }
    __atomic_store_n(&p->lock, 0, __ATOMIC_RELEASE);
    file_close(&f);
    return any;
}

static int by_name(const void *a, const void *b) { return strcmp(((const Pooled *)a)->name, ((const Pooled *)b)->name); }

void rand_pools_ready(RandPools *p) {
    for (int c = 1; c < CLASSES; c++) {
        int n = 0;
        for (int i = 0; i < p->n[c]; i++)
            if (p->item[c][i].count >= MIN_PLACED) p->item[c][n++] = p->item[c][i];
        p->n[c] = n;
        qsort(p->item[c], (size_t)n, sizeof(Pooled), by_name);
        uint32_t sum = 0;
        for (int i = 0; i < n; i++) {
            uint32_t w = 1;
            while (w * w < p->item[c][i].count) w++;
            p->item[c][i].upto = sum += w;
        }
    }
}

// ---- the draw

static uint64_t mix(uint64_t x) {   // splitmix64's last step
    x += 0x9e3779b97f4a7c15ull;
    x = (x ^ x >> 30) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ x >> 27) * 0x94d049bb133111ebull;
    return x ^ x >> 31;
}

// A replacement for name from pool c, or NULL when name is not in it (a rare one stays)
static const char *draw(const RandPools *p, int c, const char *name, uint64_t r) {
    int n = p->n[c], in = 0;
    for (int i = 0; i < n && !in; i++) in = !strcmp(p->item[c][i].name, name);
    if (!in) return NULL;
    uint32_t at = (uint32_t)(r % p->item[c][n - 1].upto);
    for (int i = 0; i < n; i++)
        if (at < p->item[c][i].upto) return p->item[c][i].name;
    return NULL;
}

// ---- the new file: the old bytes, then the changed dictionaries, then a string table with the new names behind the old ones

typedef struct { uint8_t *p; size_t n, cap; int failed; } Buf;

static uint32_t put(Buf *o, const void *src, size_t n) {   // where it went, 4-aligned
    size_t at = (o->n + 3) & ~(size_t)3;
    if (at + n > o->cap) {
        size_t cap = (at + n) * 3 / 2 + 4096;
        uint8_t *p = o->failed ? NULL : realloc(o->p, cap);
        if (!p) return o->failed = 1, 0;
        o->p = p, o->cap = cap;
    }
    memset(o->p + o->n, 0, at - o->n);
    if (src) memcpy(o->p + at, src, n);
    else memset(o->p + at, 0, n);
    o->n = at + n;
    return (uint32_t)at;
}

static void set32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8), p[2] = (uint8_t)(v >> 16), p[3] = (uint8_t)(v >> 24); }
static void set24(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8), p[2] = (uint8_t)(v >> 16); }

typedef struct { const char **s; uint32_t n, cap, first; } NewStrings;

static uint32_t string_id(NewStrings *t, const char *s) {   // s stays valid: a pool's name
    for (uint32_t i = 0; i < t->n; i++)
        if (!strcmp(t->s[i], s)) return t->first + i;
    if (t->n == t->cap) {
        const char **p = realloc(t->s, (t->cap ? t->cap * 2 : 64) * sizeof *p);
        if (!p) return UINT32_MAX;
        t->s = p, t->cap = t->cap ? t->cap * 2 : 64;
    }
    t->s[t->n] = s;
    return t->first + t->n++;
}

static void put_strings(Buf *o, const Byml *b, const NewStrings *t) {
    uint32_t total = t->first + t->n, at = put(o, NULL, 4 + 4 * ((size_t)total + 1)), pos = 4 + 4 * (total + 1);
    if (o->failed) return;
    for (uint32_t i = 0; i < total; i++) {
        const char *s = i < t->first ? byml_table(b, b->strings, i) : t->s[i - t->first];
        if (!s) s = "";
        size_t len = strlen(s) + 1;
        if (o->n + len > o->cap) {
            uint8_t *p = realloc(o->p, o->cap + len + 65536);
            if (!p) { o->failed = 1; return; }
            o->p = p, o->cap += len + 65536;
        }
        memcpy(o->p + o->n, s, len);   // no padding between strings
        o->n += len;
        set32(o->p + at + 4 + 4 * i, pos);
        pos += (uint32_t)len;
    }
    set32(o->p + at + 4 + 4 * total, pos);
    o->p[at] = BY_TABLE, set24(o->p + at + 1, total);
    set32(o->p + 8, at);
}

int rand_rewrite(const RandPools *p, unsigned on, uint32_t seed, const uint8_t *in, size_t n, uint8_t **out, size_t *out_n,
                 RandCounts *counts) {
    File f;
    if (!on || !file_open(&f, in, n)) return 0;
    Buf o = {0};
    NewStrings t = {.first = node(&f.b, f.b.strings, BY_TABLE, 4)};
    RandCounts c = {0};
    put(&o, in, n);
    for (uint32_t i = 0; i < f.n && t.first && !o.failed; i++) {
        const Placed *a = &f.a[i];
        int swap, size, gear;
        may_change(&f, a, &swap, &size, &gear);
        if (!swap && !size && !gear) continue;
        uint64_t r = mix(a->hash ^ mix(seed));
        const char *other = NULL;
        unsigned need = swap == C_BOSS ? RAND_BOSSES : swap == C_PLANT || swap == C_FRUIT ? RAND_ITEMS
                      : swap >= C_SWORD ? RAND_WEAPONS : RAND_ENEMIES;
        if (swap && (on & need)) other = draw(p, swap, a->name, r);
        if (other && !strcmp(other, a->name)) other = NULL;
        if (other) *(need == RAND_BOSSES ? &c.bosses : need == RAND_ITEMS ? &c.items : need == RAND_WEAPONS ? &c.weapons : &c.enemies) += 1;

        // the gear it holds, or what is in the chest: a copy of its Dynamic, since equal ones share one node
        uint32_t dyn_new = 0;
        const uint8_t *d = gear && (on & (RAND_WEAPONS | RAND_ITEMS)) ? dict_at(&f, a->dict, f.key[K_DYNAMIC]) : NULL;
        uint32_t dyn = d && d[3] == BY_DICT ? u32le(d + 4) : 0, nd = node(&f.b, dyn, BY_DICT, 8);
        for (uint32_t k = 0; k < nd; k++) {
            const uint8_t *e = f.b.p + dyn + 4 + k * 8;
            const char *key = byml_table(&f.b, f.b.keys, u24le(e)), *v = text_of(&f, e);
            int vc = v ? class_of(v) : C_NONE;
            if (!key || (strcmp(key, "EquipmentUser_Weapon") && strcmp(key, "EquipmentUser_Shield") && strcmp(key, "EquipmentUser_Bow") &&
                         strcmp(key, "Drop__DropActor"))) continue;
            if (!(vc == C_LOOT ? on & RAND_ITEMS : vc >= C_SWORD ? on & RAND_WEAPONS : 0)) continue;
            const char *w = draw(p, vc, v, mix(r + k + 1));
            if (!w || !strcmp(w, v)) continue;
            if (!dyn_new) dyn_new = put(&o, f.b.p + dyn, 4 + 8 * (size_t)nd);
            uint32_t id = string_id(&t, w);
            if (o.failed || id == UINT32_MAX) { o.failed = 1; break; }
            set32(o.p + dyn_new + 4 + k * 8 + 4, id);
            if (vc == C_LOOT) c.items++;
            else c.weapons++;
        }

        // the size: half to double, as likely smaller as bigger. A file without the key has no sized actor at all; those
        // keep theirs, since a new key would renumber every dictionary.
        uint32_t scale_new = 0;
        if (size && (on & RAND_SIZES) && f.key[K_SCALE] >= 0) {
            const uint8_t *e = dict_at(&f, a->dict, f.key[K_SCALE]);
            uint32_t was = e && e[3] == BY_ARRAY ? u32le(e + 4) : 0;
            float u = (float)(mix(r ^ 0x5ca1e) >> 40) / 16777216.0f, by = u < 0.5f ? 0.5f + u : 2 * u;
            uint8_t s[20] = {BY_ARRAY, 3, 0, 0, 0xd2, 0xd2, 0xd2, 0};
            for (uint32_t k = 0; k < 3; k++) {
                uint8_t ty;
                uint32_t v;
                float x = 1;
                if (was && byml_at(&f.b, was, k, &ty, &v) && ty == 0xd2) memcpy(&x, &v, 4);
                x *= by;
                memcpy(&v, &x, 4);
                set32(s + 8 + 4 * k, v);
            }
            scale_new = put(&o, s, sizeof s);
            c.sizes++;
        }
        if (!other && !dyn_new && !scale_new) continue;

        // the actor's dictionary with the new values; its keys stay in the key table's order
        uint32_t na = node(&f.b, a->dict, BY_DICT, 8), at = put(&o, NULL, 4 + 8 * ((size_t)na + 1)), m = 0;
        uint32_t id = other ? string_id(&t, other) : 0;
        if (o.failed || id == UINT32_MAX) { o.failed = 1; break; }
        int scale_in = !scale_new;
        for (uint32_t k = 0; k <= na; k++) {
            const uint8_t *e = k < na ? f.b.p + a->dict + 4 + k * 8 : NULL;
            uint32_t key = e ? u24le(e) : UINT32_MAX;
            uint8_t *to = o.p + at + 4 + 8 * m;
            if (!scale_in && key >= (uint32_t)f.key[K_SCALE]) {
                set24(to, (uint32_t)f.key[K_SCALE]), to[3] = BY_ARRAY, set32(to + 4, scale_new);
                scale_in = 1, m++, to += 8;
                if (key == (uint32_t)f.key[K_SCALE]) continue;
            }
            if (!e) break;
            memcpy(to, e, 8);
            if (other && key == (uint32_t)f.key[K_GYAML]) set32(to + 4, id);
            if (dyn_new && key == (uint32_t)f.key[K_DYNAMIC]) set32(to + 4, dyn_new);
            m++;
        }
        o.p[at] = BY_DICT, set24(o.p + at + 1, m);
        o.n = at + 4 + 8 * m;
        set32(o.p + a->slot, at);
    }
    if (t.n && !o.failed) put_strings(&o, &f.b, &t);
    free(t.s);
    file_close(&f);
    if (o.failed || !(c.enemies | c.bosses | c.items | c.weapons | c.sizes)) {
        free(o.p);
        return 0;
    }
    *out = o.p, *out_n = o.n, *counts = c;
    return 1;
}

// ---- ZGW's chest mimics

#define MIMIC "Enemy_ZGW_ChestMimic"

int zgw_mimics_mode(void) {
    const char *v = cfg_value("TOTK_ZGW_MIMICS");
    return !strcmp(v, "fewer") ? MIMICS_FEWER : !strcmp(v, "more") ? MIMICS_MORE : !strcmp(v, "off") ? MIMICS_OFF : 0;
}

// A wooden crate or barrel that may become a mimic: nothing of its own in it, nothing that waits for it, in the dry, and upright
static int plain_crate(const File *f, const Placed *a) {
    size_t n = strlen(a->name);
    int crate = starts(a->name, "Kibako") && n > 11 && !strcmp(a->name + n - 11, "_Contain_01");
    if ((!crate && strcmp(a->name, "Barrel") && strcmp(a->name, "Obj_BarrelOld_A_01")) || a->linked || a->held) return 0;
    static const int none[] = {K_DYNAMIC, K_LINKS, K_PRESENCE, K_NAME, K_WATER};
    for (size_t i = 0; i < sizeof none / sizeof *none; i++)
        if (dict_at(f, a->dict, f->key[none[i]])) return 0;
    const uint8_t *r = dict_at(f, a->dict, f->key[K_ROTATE]);
    float x[3] = {0};
    for (uint32_t k = 0; r && r[3] == BY_ARRAY && k < 3; k++) {
        uint8_t t;
        uint32_t v;
        if (byml_at(&f->b, u32le(r + 4), k, &t, &v) && t == 0xd2) memcpy(&x[k], &v, 4);
    }
    return cosf(x[0]) * cosf(x[2]) > 0.95f;   // its own up against the world's
}

int zgw_mimics_change(int mode, uint8_t *b, size_t n) {
    File f;
    if (!mode || !file_open(&f, b, n)) return 0;
    int changed = 0;
    uint32_t mimic = 0, first = 0;
    for (uint32_t i = 0; i < f.n && !first; i++)
        if (f.a[i].name && !strcmp(f.a[i].name, MIMIC)) first = f.a[i].dict, mimic = u32le(dict_at(&f, first, f.key[K_GYAML]) + 4);
    if (first && mode == MIMICS_MORE) {
        for (uint32_t i = 0; i < f.n; i++) {
            const Placed *a = &f.a[i];
            if (!a->dict || !a->name || !a->hash || !plain_crate(&f, a)) continue;
            set32(b + (dict_at(&f, a->dict, f.key[K_GYAML]) - b) + 4, mimic);   // the hash makes this dictionary its own
            changed++;
        }
    } else if (first) {   // the list of actors closes up: first a byte for each one's type, then, 4-aligned, their values
        uint32_t values = f.a[0].slot, types = values - ((f.n + 3) & ~3u), kept = 0;
        uint8_t *type = malloc(f.n);
        uint32_t *value = malloc(4 * (size_t)f.n);
        for (uint32_t i = 0; type && value && i < f.n; i++) {
            const Placed *a = &f.a[i];
            if (a->name && !strcmp(a->name, MIMIC) && !a->linked && !a->held && (mode == MIMICS_OFF || mix(a->hash) % 2)) {
                changed++;
                continue;
            }
            type[kept] = b[types + i], value[kept++] = u32le(b + a->slot);
        }
        if (changed) {
            memset(b + types, 0, ((f.n + 3) & ~3u) + 4 * (size_t)f.n);
            memcpy(b + types, type, kept);
            values = types + ((kept + 3) & ~3u);
            for (uint32_t i = 0; i < kept; i++) set32(b + values + 4 * i, value[i]);
            set24(b + types - 3, kept);
        }
        free(type), free(value);
    }
    file_close(&f);
    return changed;
}
