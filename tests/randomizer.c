// Standalone. No game files or GPU required: cc -O2 -Iruntime tests/randomizer.c
// On a made-up placement file: the same seed gives the same file and another seed another one, only what a switch covers
// changes, and named, conditional, linked and logic-held actors, rare names and actors without a class stay.
#undef NDEBUG
#include "../runtime/randomizer.c"
#include <assert.h>
#include <stdio.h>

int cfg_bool(const char *k) { return (void)k, 0; }
int cfg_int(const char *k) { return (void)k, 0; }
const char *cfg_value(const char *k) { return (void)k, ""; }

// ---- a small BYML writer: keys and strings by index, nodes from the leaves up
static const char *const keys[] = {"Actors", "AiGroups", "Drop__DropActor", "Dst", "Dynamic", "EquipmentUser_Weapon", "Gyaml", "Hash",
                                   "Links", "Logic", "Name", "Presence", "Reference", "References", "Scale", "StartEvent"};
enum { ACTORS, AIGROUPS, DROP, DST, DYNAMIC, WEAPON, GYAML, HASH, LINKS, LOGIC, NAME, PRESENCE, REFERENCE, REFERENCES, SCALE, EVENT, KEYS };
static uint8_t file[1 << 20];
static size_t len;
static const char *strs[64];
static uint32_t nstrs;

static uint32_t str(const char *s) {
    for (uint32_t i = 0; i < nstrs; i++)
        if (!strcmp(strs[i], s)) return i;
    strs[nstrs] = s;
    return nstrs++;
}
static uint32_t u64_at(uint64_t v) {
    uint32_t at = (uint32_t)len;
    memcpy(file + len, &v, 8), len += 8;
    return at;
}
typedef struct { int key; uint8_t type; uint32_t v; } Ent;
static uint32_t dict(const Ent *e, int n) {
    uint32_t at = (uint32_t)len;
    file[at] = BY_DICT, set24(file + at + 1, (uint32_t)n);
    for (int i = 0; i < n; i++) set24(file + at + 4 + 8 * i, (uint32_t)e[i].key), file[at + 7 + 8 * i] = e[i].type, set32(file + at + 8 + 8 * i, e[i].v);
    len += 4 + 8 * (size_t)n;
    return at;
}
static uint32_t array(const uint32_t *v, int n) {
    uint32_t at = (uint32_t)len, pad = ((uint32_t)n + 3) & ~3u;
    file[at] = BY_ARRAY, set24(file + at + 1, (uint32_t)n);
    for (int i = 0; i < n; i++) file[at + 4 + i] = BY_DICT, set32(file + at + 4 + pad + 4 * i, v[i]);
    len += 4 + pad + 4 * (size_t)n;
    return at;
}
static uint32_t table(const char *const *s, uint32_t n) {
    uint32_t at = (uint32_t)len, pos = 4 + 4 * (n + 1);
    file[at] = BY_TABLE, set24(file + at + 1, n);
    for (uint32_t i = 0; i <= n; i++) {
        set32(file + at + 4 + 4 * i, pos);
        if (i < n) strcpy((char *)file + at + pos, s[i]), pos += (uint32_t)strlen(s[i]) + 1;
    }
    len = (at + pos + 3) & ~3u;
    return at;
}

static uint32_t actors[2000];
static int n_actors;
static uint64_t actor(const char *name, uint32_t dynamic, uint32_t links, int extra) {   // extra: NAME, PRESENCE or 0
    uint64_t hash = 0x1234567800000000ull * 7 + (uint64_t)n_actors * 0x9e3779b97f4a7c15ull + 1;
    Ent e[8];
    int n = 0;
    uint32_t h = u64_at(hash);
    if (dynamic) e[n++] = (Ent){DYNAMIC, BY_DICT, dynamic};
    e[n++] = (Ent){GYAML, BY_STR, str(name)};
    e[n++] = (Ent){HASH, 0xd5, h};
    if (links) e[n++] = (Ent){LINKS, BY_ARRAY, links};
    if (extra) e[n++] = (Ent){extra, BY_STR, str("x")};
    actors[n_actors++] = dict(e, n);
    return hash;
}

static const char *name_in(const uint8_t *p, size_t n, int i, float *scale, const char **weapon) {
    File f;
    assert(file_open(&f, p, n) && f.n == (uint32_t)n_actors);
    const char *s = f.a[i].name;
    const uint8_t *e = dict_at(&f, f.a[i].dict, f.key[K_SCALE]), *d = dict_at(&f, f.a[i].dict, f.key[K_DYNAMIC]);
    if (scale) memcpy(scale, e ? f.b.p + u32le(e + 4) + 8 : (const uint8_t *)"\0\0\0", 4);
    if (weapon) *weapon = d ? byml_str(&f.b, u32le(d + 4), "EquipmentUser_Weapon") : NULL;
    file_close(&f);
    return s;
}

int main(void) {
    len = 16;
    uint32_t sword[2] = {dict((Ent[]){{WEAPON, BY_STR, str("Weapon_Sword_001")}}, 1), dict((Ent[]){{WEAPON, BY_STR, str("Weapon_Sword_002")}}, 1)};
    uint32_t event = dict((Ent[]){{EVENT, BY_STR, str("Go")}}, 1);
    static const char *const kinds[] = {"Enemy_Bokoblin_Junior", "Enemy_Wizzrobe_Fire", "Enemy_Lizalfos_Middle", "Enemy_Keese_AllDay",
                                        "Enemy_Toby_Junior", "Enemy_Giant_Junior", "Enemy_Lynel_Dark", "Item_Mushroom_A", "Item_Plant_B"};
    for (int i = 0; i < 900; i++) actor(kinds[i % 9], i % 9 ? 0 : sword[i / 9 % 2], 0, 0);   // both enemies of a pair share one node
    int still = n_actors;
    actor("Enemy_Bokoblin_Junior", 0, 0, NAME), actor("Enemy_Bokoblin_Junior", 0, 0, PRESENCE);
    actor("Enemy_Bokoblin_Junior", event, 0, 0), actor("Enemy_Lizalfos_Senior", 0, 0, 0);      // placed once: rare
    enum { CRATES = 60 };
    for (int i = 0; i < CRATES; i++) {
        actor(MIMIC, 0, 0, 0), actor("Kibako_Contain_01", 0, 0, 0);
        actor("Kibako_Contain_01", event, 0, 0), actor("TBox_Field_Iron", 0, 0, 0);   // with something in it; a real chest
    }
    actor("Enemy_DungeonBoss_Zora", 0, 0, 0), actor("Npc_Someone", 0, 0, 0), actor("Enemy_Treant_E_Dummy", 0, 0, 0);
    uint64_t target = actor("Enemy_Bokoblin_Junior", 0, 0, 0), held = actor("Enemy_Bokoblin_Junior", 0, 0, 0);
    uint32_t link = dict((Ent[]){{DST, 0xd5, u64_at(target)}, {NAME, BY_STR, str("Reference")}}, 2);
    actor("Enemy_Bokoblin_Junior", 0, array(&link, 1), 0);
    uint32_t ref = dict((Ent[]){{REFERENCE, 0xd5, u64_at(held)}}, 1);
    uint32_t group = dict((Ent[]){{LOGIC, BY_STR, str("A_Quest.logic")}, {REFERENCES, BY_ARRAY, array(&ref, 1)}}, 2);
    uint32_t root = dict((Ent[]){{ACTORS, BY_ARRAY, array(actors, n_actors)}, {AIGROUPS, BY_ARRAY, array(&group, 1)}}, 2);
    uint32_t kt = table(keys, KEYS), st = table(strs, nstrs);
    memcpy(file, "YB\7\0", 4), set32(file + 4, kt), set32(file + 8, st), set32(file + 12, root);

    RandPools *p = rand_pools_new();
    assert(rand_collect(p, file, len));
    rand_pools_ready(p);
    uint8_t *a = NULL, *b = NULL;
    size_t an = 0, bn = 0;
    RandCounts c;
    assert(!rand_rewrite(p, 0, 1, file, len, &a, &an, &c));
    assert(rand_rewrite(p, 31, 1, file, len, &a, &an, &c) && rand_rewrite(p, 31, 1, file, len, &b, &bn, &c));
    assert(an == bn && !memcmp(a, b, an) && c.enemies > 100 && c.bosses > 50 && c.items > 50 && c.weapons > 20 && c.sizes >= 900);
    free(b);
    assert(rand_rewrite(p, 31, 2, file, len, &b, &bn, &c) && (an != bn || memcmp(a, b, an)));
    free(b);
    int swords = 0;
    for (int i = 0; i < n_actors; i++) {
        float s;
        const char *w, *was = name_in(file, len, i, NULL, NULL), *now = name_in(a, an, i, &s, &w);
        if (i >= still) {
            assert(!strcmp(was, now));
            if (i != still + 3) assert(s == 0);   // the rare one may have another size
            continue;
        }
        assert(class_of(was) == class_of(now) && s >= 0.5f && s <= 2.0f);
        if (i % 9 == 0) swords += strcmp(w, i / 9 % 2 ? "Weapon_Sword_002" : "Weapon_Sword_001") != 0, assert(starts(w, "Weapon_Sword_"));
    }
    assert(swords > 20 && swords < 80);
    free(a);

    // one switch at a time
    assert(rand_rewrite(p, RAND_BOSSES, 1, file, len, &a, &an, &c) && c.bosses && !c.enemies && !c.items && !c.weapons && !c.sizes);
    for (int i = 0; i < n_actors; i++) assert(class_of(name_in(file, len, i, NULL, NULL)) == C_BOSS || !strcmp(name_in(file, len, i, NULL, NULL), name_in(a, an, i, NULL, NULL)));
    free(a);
    // the chest mimics: gone, half of them gone, or more in place of the plain crates; the rest stays in its order
    int had = 0, left = 0, more = 0;
    for (int mode = MIMICS_FEWER; mode <= MIMICS_OFF; mode++) {
        uint8_t *m = malloc(len);
        memcpy(m, file, len);
        int changed = zgw_mimics_change(mode, m, len), n[2] = {0}, j = 0;
        File f, g;
        assert(changed && file_open(&f, file, len) && file_open(&g, m, len));
        assert(g.n == f.n - (mode == MIMICS_MORE ? 0 : (uint32_t)changed));
        for (uint32_t i = 0; i < f.n; i++) {
            int was = !strcmp(f.a[i].name, MIMIC);
            had += was;
            if ((uint32_t)j < g.n && g.a[j].hash == f.a[i].hash) {
                int is = !strcmp(g.a[j].name, MIMIC);
                n[is]++;
                assert(was ? is : !is ? !strcmp(f.a[i].name, g.a[j].name) : mode == MIMICS_MORE && !strcmp(f.a[i].name, "Kibako_Contain_01"));
                if (is && !was) assert(!dict_at(&f, f.a[i].dict, f.key[K_DYNAMIC]));
                j++;
            } else assert(was);
        }
        assert(j == (int)g.n);
        if (mode == MIMICS_OFF) assert(n[1] == 0);
        if (mode == MIMICS_FEWER) left = n[1];
        if (mode == MIMICS_MORE) more = n[1];
        file_close(&f), file_close(&g);
        free(m);
    }
    assert(had == 3 * CRATES && left > CRATES / 4 && left < CRATES * 3 / 4 && more == 2 * CRATES);
    // cut off and damaged files are refused or left valid, never read past their end
    for (size_t n = 0; n < len; n += 997) {
        uint8_t *cut = malloc(n ? n : 1);
        memcpy(cut, file, n);
        if (rand_rewrite(p, 31, 1, cut, n, &a, &an, &c)) free(a);
        zgw_mimics_change(MIMICS_OFF, cut, n);
        free(cut);
    }
    rand_pools_free(p);
    puts("randomizer: ok");
    return 0;
}
