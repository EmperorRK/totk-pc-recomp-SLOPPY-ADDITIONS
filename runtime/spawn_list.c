// The actor spawner's list (spawner.h spawner_category_count ..): every actor the Cheats tab's Spawn group offers, by
// category, with the name the game shows for it. It is made on the first call from the game's files as this start serves
// them, so it follows the game's language and the mods that are on, whichever they are: a mod's new actors are in it, and
// an actor a mod renames has the mod's name. Changing the mods takes a restart, which makes the list again.
//
// The game's own actors: the ones it names in its item, Hyrule Compendium and horse messages (Mals/<locale>.Product.<n>.
// sarc.zs, ActorMsg/PouchContent, PictureBook and Horse) that have an actor pack. That keeps out the test, manager and
// placement-only actors that do nothing or crash on their own. A Zonai device is named by its capsule
// (SpObj_<device>_Capsule_<variant>) and listed as the device itself where the game has one. Cooked meals have no actor
// of their own (the cooking pot makes them), so food is the roasted, frozen and boiled items.
//
// A mod's actors: every Pack/Actor/<actor>.pack.zs a mod adds whose actor is in the game's actor table (RSDB/ActorInfo as
// served; the game makes no actor without a row there), save those of the System category (a mannequin for Link's
// equipment screen, say). Mods often leave an actor without a name in the text the game reads: one mod's text replaces
// another's whole, and a mod may ship its text for one language only. So the name is looked for in each mod's own text
// too, the game's language first, then US English, then any other; an actor without a name anywhere shows its internal
// one.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fs.h"
#include "gamefile.h"
#include "host.h"
#include "mods.h"
#include "platform/platform.h"
#include "restbl.h"
#include "spawner.h"

int sarc_member(const uint8_t *p, size_t n, const char *name, size_t *at, size_t *size);   // restbl.c

#define ACTOR 64   // spawner.c valid_name takes shorter names only
#define TEXT 96

// The categories in menu order, each with the starts of its actors' names. The first match wins; "mods" takes what a mod
// adds and no start fits, and an actor of the game's own that fits none is left out.
static const struct { const char *id, *starts[4]; } kinds[] = {
    {"enemies", {"Enemy_"}},
    {"weapons", {"Weapon_Sword_", "Weapon_Lsword_", "Weapon_Spear_"}},
    {"bows", {"Weapon_Bow_", "NormalArrow"}},   // with the arrows
    {"shields", {"Weapon_Shield_"}},
    {"food", {"Item_Roast", "Item_Chilled", "Item_Boiled"}},
    {"materials", {"Item_", "Animal_Insect_"}},
    {"zonai", {"SpObj_"}},
    {"animals", {"Animal_", "Horse_"}},
    {"armor", {"Armor_"}},
    {"objects", {"Obj_"}},
    {"mods", {0}},
};
#define KINDS ((int)(sizeof kinds / sizeof *kinds))
#define KIND_MODS (KINDS - 1)

static int kind_of(const char *actor) {
    for (int k = 0; k < KIND_MODS; k++)
        for (int i = 0; i < 4 && kinds[k].starts[i]; i++)
            if (!strncmp(actor, kinds[k].starts[i], strlen(kinds[k].starts[i]))) return k;
    return KIND_MODS;
}

// ---- growing arrays

typedef struct { void *at; size_t n, cap; } Array;

static void *array_add(Array *a, size_t size) {
    if (a->n == a->cap) {
        size_t cap = a->cap ? a->cap * 2 : 256;
        void *p = realloc(a->at, cap * size);
        if (!p) return NULL;
        a->at = p, a->cap = cap;
    }
    return memset((char *)a->at + a->n++ * size, 0, size);
}

// ---- names: <actor>_Name labels, sorted by actor, the best source of each first

typedef struct { char actor[ACTOR], text[TEXT]; int rank; } Name;
typedef struct { char actor[ACTOR]; const char *mod; int registered; } Added;
enum { RANK_LISTED = 3 };   // served text: ranks below it are the three message files whose actors are listed

static int by_name(const void *a, const void *b) {
    const Name *x = a, *y = b;
    int c = strcmp(x->actor, y->actor);
    return c ? c : x->rank - y->rank;
}
// Name and Added both start with the actor
static int by_actor(const void *a, const void *b) { return strcmp(a, b); }

typedef struct { Array *names; const Array *only; int rank, from; } NamesIn;

static void name_label(const char *label, size_t len, const uint8_t *txt, size_t txt_n, uint32_t index, void *ctx) {
    NamesIn *in = ctx;
    char actor[ACTOR];
    if (len <= 5 || len - 5 >= ACTOR || memcmp(label + len - 5, "_Name", 5)) return;
    memcpy(actor, label, len - 5);
    actor[len - 5] = 0;
    if (in->only && !bsearch(actor, in->only->at, in->only->n, sizeof(Added), by_actor)) return;
    char text[TEXT];
    msbt_text(txt, txt_n, index, text, sizeof text);
    size_t k = 0;
    for (const char *s = text; *s; s++) {
        if ((uint8_t)*s < ' ' && !k) continue;
        // the message font's private characters (U+E000 to U+F8FF): the menu's font has none of them
        if ((uint8_t)s[0] == 0xee || ((uint8_t)s[0] == 0xef && (uint8_t)s[1] < 0xa4)) {
            if (!s[1] || !s[2]) break;
            s += 2;
            continue;
        }
        text[k++] = (uint8_t)*s < ' ' ? ' ' : *s;
    }
    while (k && text[k - 1] == ' ') k--;
    text[k] = 0;
    Name *e = k ? array_add(in->names, sizeof *e) : NULL;
    if (!e) return;
    snprintf(e->actor, sizeof e->actor, "%s", actor);
    snprintf(e->text, sizeof e->text, "%s", text);
    e->rank = in->rank;
}

static void name_member(const char *name, const uint8_t *data, size_t size, void *ctx) {
    static const char *const listed[RANK_LISTED] = {"PouchContent.msbt", "PictureBook.msbt", "Horse.msbt"};
    NamesIn *in = ctx;
    if (strncmp(name, "ActorMsg/", 9)) return;
    int r = 0;
    while (r < RANK_LISTED && strcmp(name + 9, listed[r])) r++;
    in->rank = in->from + r;
    msbt_each(data, size, name_label, in);
}

// The names of a message archive (already unpacked; freed here). only: just these actors'. from: the rank it starts at.
static int names_add(void *sarc, size_t n, Array *names, const Array *only, int from) {
    NamesIn in = {names, only, 0, from};
    int ok = sarc && restbl_sarc_each(sarc, n, name_member, &in);
    free(sarc);
    return ok;
}

// The best name of actor, or NULL. names is sorted.
static const Name *name_find(const Array *names, const char *actor) {
    const Name *at = names->at;
    size_t lo = 0, hi = names->n;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (strcmp(at[mid].actor, actor) < 0) lo = mid + 1;
        else hi = mid;
    }
    return lo < names->n && !strcmp(at[lo].actor, actor) ? &at[lo] : NULL;
}

typedef struct { const char *mals; const char *locale; Array *names; const Array *only; int from; } ModText;

static int mod_text(const char *file, int kind, uint64_t size, void *ctx) {
    ModText *t = ctx;
    (void)size;
    size_t len = strlen(file);
    if (kind != PLAT_FS_FILE || len < 8 || strcmp(file + len - 8, ".sarc.zs") || !strstr(file, ".Product.")) return 1;
    int from = !strncmp(file, t->locale, 4) ? 0 : !strncmp(file, "USen", 4) ? 10 : 20;
    char path[2400];
    snprintf(path, sizeof path, "%s/%s", t->mals, file);
    size_t n = 0;
    void *sarc = romfs_read_plain_file(path, &n);
    names_add(sarc, n, t->names, t->only, t->from + from);
    return 1;
}

// ---- the actors mods add

// The mod whose RomFS folder holds the file, by its path: the menu may have moved the mods since the start.
static const char *mod_of(const char *file) {
    for (int i = 0; i < mods_count(); i++) {
        const ModInfo *m = mods_at(i);
        size_t n = strlen(m->romfs);
        if (n && !strncmp(file, m->romfs, n) && (file[n] == '/' || file[n] == '\\')) return m->name;
    }
    return "";
}

// pack's actor (Pack/Actor/<actor>.pack.zs) into out; 0 when it is no actor pack
static int pack_actor(const char *pack, char out[ACTOR]) {
    size_t n = strlen(pack);
    if (n <= 20 || strncmp(pack, "Pack/Actor/", 11) || strcmp(pack + n - 8, ".pack.zs") || n - 19 >= ACTOR) return 0;
    memcpy(out, pack + 11, n - 19);
    out[n - 19] = 0;
    return !strchr(out, '/');
}

static void added_collect(Array *added) {
    for (size_t k = 0, n = romfs_overlay_count(); k < n; k++) {
        const char *file;
        uint64_t size;
        int is_added;
        char actor[ACTOR];
        const char *rel = romfs_overlay(k, &file, &size, &is_added);
        if (!rel || !is_added || !pack_actor(rel, actor)) continue;
        Added *a = array_add(added, sizeof *a);
        if (!a) return;
        snprintf(a->actor, sizeof a->actor, "%s", actor);
        a->mod = strdup(mod_of(file));
        if (!a->mod) a->mod = "";
    }
    qsort(added->at, added->n, sizeof(Added), by_actor);
}

// Marks the added actors the game's actor table has a row for
static void added_check(Array *added) {
    const char *rel = romfs_find("RSDB/ActorInfo.Product.", ".rstbl.byml.zs");
    size_t n = 0;
    uint8_t *file = rel ? romfs_read_plain(rel, &n) : NULL, t;
    Byml b;
    uint32_t row;
    if (file && byml_open(&b, file, n))
        for (uint32_t i = 0; byml_at(&b, b.root, i, &t, &row); i++) {
            const char *id = t == BY_DICT ? byml_str(&b, row, "__RowId") : NULL;
            Added *a = id ? bsearch(id, added->at, added->n, sizeof *a, by_actor) : NULL;
            if (!a) continue;
            const char *category = byml_str(&b, row, "Category");
            a->registered = !category || strcmp(category, "System");
        }
    free(file);
}

// ---- the list

typedef struct { const char *actor, *name, *mod; int kind; } Item;
typedef struct { const char *id, **names; const Item *items; int n; } Category;
static Category cats[KINDS];
static int ncats, made;
static PlatMutex lock = PLAT_MUTEX_INIT;

static int by_menu(const void *a, const void *b) {
    const Item *x = a, *y = b;
    int c = x->kind - y->kind;
    if (!c) c = strcasecmp(x->name, y->name);
    return c ? c : strcmp(x->actor, y->actor);
}
static int by_item_actor(const void *a, const void *b) {
    const Item *x = a, *y = b;
    int c = strcmp(x->actor, y->actor);
    return c ? c : strcmp(x->name, y->name);
}

static void item_add(Array *items, const char *actor, const char *name, const char *mod) {
    int kind = kind_of(actor);
    if (kind == KIND_MODS && !mod) return;
    const char *a = strdup(actor), *n = strdup(name);
    Item *it = a && n ? array_add(items, sizeof *it) : NULL;
    if (it) *it = (Item){a, n, mod ? mod : "", kind};
}

static int has_pack(const char *actor) {
    char rel[ACTOR + 24];
    snprintf(rel, sizeof rel, "Pack/Actor/%s.pack.zs", actor);
    return romfs_file_exists(rel);
}

// SpObj_<device>_Capsule_<variant> to the device itself where the game has it: SpObj_<device>_<variant>, _A_01 or plain
static void device_of(char actor[ACTOR]) {
    char *cap = strncmp(actor, "SpObj_", 6) ? NULL : strstr(actor + 6, "_Capsule_");
    if (!cap) return;
    int len = (int)(cap - actor);
    char to[3][ACTOR + 8];
    snprintf(to[0], sizeof to[0], "%.*s_%s", len, actor, cap + 9);
    snprintf(to[1], sizeof to[1], "%.*s_A_01", len, actor);
    snprintf(to[2], sizeof to[2], "%.*s", len, actor);
    for (int i = 0; i < 3; i++)
        if (strlen(to[i]) < ACTOR && has_pack(to[i])) {
            strcpy(actor, to[i]);
            return;
        }
}

static void list_make(void) {
    uint64_t t0 = plat_now_ns();
    Array names = {0}, added = {0}, items = {0};
    char prefix[32];
    snprintf(prefix, sizeof prefix, "Mals/%s.Product.", mods_mals_locale());
    const char *rel = romfs_find(prefix, ".sarc.zs");
    size_t n = 0;
    void *sarc = rel ? romfs_read_plain(rel, &n) : NULL;
    if (!names_add(sarc, n, &names, NULL, 0)) rt_log("spawner: no actor names in %s", rel ? rel : prefix);
    qsort(names.at, names.n, sizeof(Name), by_name);
    added_collect(&added);
    if (added.n) added_check(&added);

    // the names mods' own texts have for their actors, when the served text leaves one without
    size_t registered = 0, unnamed = 0;
    Added *add = added.at;
    for (size_t i = 0; i < added.n; i++)
        if (add[i].registered) registered++, unnamed += !name_find(&names, add[i].actor);
    if (unnamed) {
        for (int i = 0; i < mods_count(); i++) {
            const ModInfo *m = mods_at(i);
            if (!m->romfs[0] || !(m->added || m->replaced || m->merged)) continue;   // not served this start
            char mals[2100];
            snprintf(mals, sizeof mals, "%s/Mals", m->romfs);
            ModText t = {mals, mods_mals_locale(), &names, &added, 100 + 100 * i};
            plat_fs_list(mals, mod_text, &t);
        }
        qsort(names.at, names.n, sizeof(Name), by_name);
    }

    const Name *nm = names.at;
    for (size_t i = 0; i < names.n; i++) {
        if ((i && !strcmp(nm[i].actor, nm[i - 1].actor)) || nm[i].rank >= RANK_LISTED) continue;
        char actor[ACTOR];
        strcpy(actor, nm[i].actor);
        device_of(actor);
        if (!has_pack(actor) || (added.n && bsearch(actor, added.at, added.n, sizeof(Added), by_actor))) continue;
        item_add(&items, actor, nm[i].text, NULL);
    }
    // two capsules can stand for one device: listed once
    qsort(items.at, items.n, sizeof(Item), by_item_actor);
    Item *it = items.at;
    size_t kept = 0;
    for (size_t i = 0; i < items.n; i++)
        if (!kept || strcmp(it[i].actor, it[kept - 1].actor)) it[kept++] = it[i];
    items.n = kept;
    for (size_t i = 0; i < added.n; i++) {
        if (!add[i].registered) continue;
        const Name *name = name_find(&names, add[i].actor);
        item_add(&items, add[i].actor, name ? name->text : add[i].actor, add[i].mod);
    }
    free(names.at);
    free(added.at);

    qsort(items.at, items.n, sizeof(Item), by_menu);
    it = items.at;
    for (size_t i = 0; i < items.n;) {
        size_t end = i;
        while (end < items.n && it[end].kind == it[i].kind) end++;
        Category *c = &cats[ncats];
        c->names = malloc((end - i) * sizeof *c->names);
        if (!c->names) break;
        c->id = kinds[it[i].kind].id, c->items = it + i, c->n = (int)(end - i);
        for (size_t k = i; k < end; k++) c->names[k - i] = it[k].name;
        ncats++;
        i = end;
    }
    rt_log("spawner: %d actors in %d categories, %d of them from mods (%d packs added, %d without a row or of the System "
           "category); %d ms",
           (int)items.n, ncats, (int)registered, (int)added.n, (int)(added.n - registered),
           (int)((plat_now_ns() - t0) / 1000000));
}

int spawner_category_count(void) {
    plat_mutex_lock(&lock);
    if (!made && romfs_file_count()) {   // asked before the file system is up: the next call makes it
        made = 1;
        list_make();
    }
    int n = ncats;
    plat_mutex_unlock(&lock);
    return n;
}

static const Item *item(int c, int i) { return c >= 0 && c < ncats && i >= 0 && i < cats[c].n ? &cats[c].items[i] : NULL; }

const char *spawner_category(int c) { return c >= 0 && c < ncats ? cats[c].id : ""; }
int spawner_item_count(int c) { return c >= 0 && c < ncats ? cats[c].n : 0; }
const char *spawner_item_actor(int c, int i) { return item(c, i) ? item(c, i)->actor : ""; }
const char *spawner_item_mod(int c, int i) { return item(c, i) ? item(c, i)->mod : ""; }
const char *const *spawner_item_names(int c) { return c >= 0 && c < ncats ? cats[c].names : NULL; }

const char *spawner_find(const char *typed) {
    int n = spawner_category_count();
    for (int by_shown = 0; by_shown < 2; by_shown++)   // an actor's own name before a shown one
        for (int c = 0; c < n; c++)
            for (int i = 0; i < cats[c].n; i++) {
                const Item *it = &cats[c].items[i];
                if (!strcasecmp(by_shown ? it->name : it->actor, typed)) return it->actor;
            }
    return NULL;
}
