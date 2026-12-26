// The list of served files (runtime/overlay.c) against a plain search, on random lists. No files are read.
#define T_HOST
#include "overlay.h"

#include "files_test.h"

enum { GAME = 40, NEW = 12, MOST = 200 };
static const char *game_name[GAME], *new_name[NEW];
static OverlayList list;

// ---- what the contest told, by the number in id.size that each entry has to itself
static struct { uint64_t loser, winner; } told[MOST];
static int ntold;
static void beaten(const Overlay *o, const Overlay *by) { told[ntold].loser = o->id.size, told[ntold++].winner = by->id.size; }

// The order in words: texture packs below other mods, all mods above a player's folder, that above the port; a higher
// mod is one with a smaller place; patches above merged files above a mod's own.
static int wins(const Overlay *a, const Overlay *b) {
    if (a->from != b->from) return a->from > b->from;
    if (a->mod != b->mod) return a->mod < b->mod;
    return a->part > b->part;
}

static Overlay any(uint64_t *s, uint64_t number, char *path) {
    int i = (int)(t_rand(s) % (GAME + NEW));
    Overlay o = {.file = i < GAME ? (uint64_t)i * 3 : ROM_NONE, .name = i < GAME ? game_name[i] : new_name[i - GAME], .path = path};
    o.from = (int)(t_rand(s) % 4);
    o.mod = o.from >= FROM_TEXTURES ? (int)(t_rand(s) % 4) * 2 + (o.from == FROM_MOD) : -1;
    o.part = o.mod >= 0 ? (int)(t_rand(s) % 5) : 0;
    o.id.size = number, o.id.write_time = number * 7, o.listed = t_rand(s) & 1, o.sized = t_rand(s) & 1;
    sprintf(path, "disk/%llu", (unsigned long long)number);
    return o;
}
static int same_path(const Overlay *a, const Overlay *b) { return a->file == b->file && !strcmp(a->name, b->name); }

// The index of the game's files: every third one has a place in the lists.
static RomIndex game_index(void) {
    enum { N = GAME * 3, NAMES = 24 + 24 * N };
    static uint8_t file[NAMES + 9 * N];
    if (!*file) {
        memcpy(file, "TOTKRFS1", 8), t_le(t_le(file + 8, N, 8), NAMES, 8);
        for (int i = 0; i < N; i++) t_le(t_le(file + 24 + 24 * i + 16, (uint64_t)i * 9, 4), 9, 4), sprintf((char *)file + NAMES + 9 * i, "Game/%03d", i);
    }
    RomIndex x;
    CHECK(!rom_index_open(&x, file, sizeof file, 0), "the index is refused");
    return x;
}

static int odd(const Overlay *o, void *ctx) {
    const Overlay **next = ctx;
    CHECK(o == (*next)++, "not seen in its place");
    return o->id.size & 1;
}

static void round_of(uint64_t *s) {
    static Overlay all[MOST];
    static char paths[MOST][32], names[MOST][32];
    int n = (int)(t_rand(s) % MOST);
    OverlayList more = {0};
    int first = (int)(t_rand(s) % (n + 1)), made = 0;
    for (int i = 0; i < n; i++) {
        Overlay o = any(s, (uint64_t)made, paths[made]);
        int twice = 0;   // one owner has a path once
        for (int k = 0; k < made; k++) twice |= same_path(&all[k], &o) && !wins(&all[k], &o) && !wins(&o, &all[k]);
        if (twice) continue;
        all[made++] = o;
        char *name = names[made - 1], path[32];
        strcpy(name, o.name), strcpy(path, o.path);
        o.name = name, o.path = path;
        overlay_add(i < first ? &list : &more, &o);
        memset(name, 'x', 3), memset(path, 'x', 3);   // the list has copies
    }
    overlay_join(&list, &more);
    CHECK(!more.n && !more.at && list.n == (size_t)made, "%zu and %zu of %d joined", list.n, more.n, made);
    for (int i = 0; i < made; i++) CHECK(list.at[i].id.size == (uint64_t)i && !strcmp(list.at[i].path, paths[i]), "entry %d after the join", i);

    ntold = 0;
    overlay_contest(&list, beaten);
    int winners = 0;
    for (int i = 0; i < made; i++) {
        int best = i;
        for (int k = 0; k < made; k++) if (same_path(&all[i], &all[k]) && wins(&all[k], &all[best])) best = k;
        const Overlay *o = overlay_find(&list, all[i].file, all[i].name);
        CHECK(o && o->id.size == (uint64_t)best, "%s is served by %d, not %d", all[i].name, o ? (int)o->id.size : -1, best);
        if (!o) continue;
        CHECK(same_path(o, &all[best]) && !strcmp(o->path, all[best].path) && o->from == all[best].from && o->mod == all[best].mod &&
              o->part == all[best].part && o->listed == all[best].listed && o->sized == all[best].sized, "the winner changed");
        int said = 0;
        for (int k = 0; k < ntold; k++) said += told[k].loser == (uint64_t)i && told[k].winner == (uint64_t)best;
        CHECK(said == (best != i), "%d losing to %d was told %d times", i, best, said);
        winners += best == i;
        for (int k = 0; k < made; k++) CHECK(overlay_beats(&all[i], &all[k]) == wins(&all[i], &all[k]), "overlay_beats of %d and %d", i, k);
    }
    CHECK(list.n == (size_t)winners, "%zu entries for %d paths", list.n, winners);
    CHECK(!overlay_find(&list, 1, NULL) && !overlay_find(&list, ROM_NONE, "zz/none") && !overlay_find(&list, ROM_NONE, ""), "found one that is not there");

    for (int k = 0; k < 20; k++) {
        char path[32];
        Overlay o = any(s, 1000 + (uint64_t)k, path);
        const Overlay *had = overlay_find(&list, o.file, o.name);
        Overlay was = had ? *had : (Overlay){.from = FROM_PORT, .mod = -1};
        size_t before = list.n;
        Overlay *now = overlay_serve(&list, o.file, had ? had->name : o.name, path, &o.id);
        memset(path, 'x', 3);
        CHECK(now == overlay_find(&list, o.file, o.name) && list.n == before + !had, "%s served, %zu entries after %zu", o.name, list.n, before);
        CHECK(!strcmp(now->name, o.name) && !strncmp(now->path, "disk/", 5) && now->id.size == o.id.size && now->id.write_time == o.id.write_time, "another file is served");
        CHECK(now->from == was.from && now->mod == was.mod && now->part == was.part && now->sized == was.sized && !now->listed, "its owner changed");
    }
    for (size_t k = 1; k < list.n; k++) CHECK(!(same_path(&list.at[k - 1], &list.at[k])), "a path twice");

    const Overlay *next = list.at;
    size_t odds = 0, before = list.n;
    uint64_t kept[MOST + 20];
    for (size_t k = 0; k < list.n; k++) if (list.at[k].id.size & 1) kept[odds++] = list.at[k].id.size;
    overlay_filter(&list, odd, &next);
    CHECK(next == list.at + before && list.n == odds, "%zu kept, not %zu", list.n, odds);
    for (size_t k = 0; k < list.n; k++) CHECK(list.at[k].id.size == kept[k], "kept in another order");

    // numbers: the game's stay, the added ones follow in the order of their names, as rom_index.c finds them
    RomIndex x = game_index();
    size_t added = 0;
    for (size_t k = 0; k < list.n; k++) added += list.at[k].file == ROM_NONE;
    size_t numbered = overlay_number(&list, &x);
    CHECK(numbered == added && x.nadded == added, "%zu numbered of %zu", numbered, added);
    for (size_t k = list.n - added; k < list.n; k++)
        CHECK(rom_find_all(&x, list.at[k].name) == list.at[k].file && overlay_find(&list, list.at[k].file, NULL) == &list.at[k], "%s has another number", list.at[k].name);
    free(x.added);
    for (size_t k = 1; k < list.n; k++) CHECK(list.at[k - 1].file < list.at[k].file, "the numbers do not rise");
    overlay_free(&list);
    CHECK(!list.n && !list.at && !list.cap, "not empty after overlay_free");
}

int main(void) {
    static char names[GAME + NEW][16];
    for (int i = 0; i < GAME; i++) sprintf(names[i], "Game/%03d", i * 3), game_name[i] = names[i];
    for (int i = 0; i < NEW; i++) sprintf(names[GAME + i], "%c/%d", i % 2 ? 'a' : 'Z', i), new_name[i] = names[GAME + i];
    // one mod with a path in two spellings: the same one wins, in whatever order they were found
    for (int turn = 0; turn < 2; turn++) {
        for (int i = 0; i < 2; i++) overlay_add(&list, &(Overlay){.file = 3, .name = "A", .path = i ^ turn ? "m/a" : "m/A", .from = FROM_MOD});
        ntold = 0, overlay_contest(&list, beaten);
        CHECK(list.n == 1 && !strcmp(list.at[0].path, "m/A") && ntold == 1, "%s wins in turn %d", list.at[0].path, turn);
        overlay_free(&list);
    }
    overlay_contest(&list, beaten);
    CHECK(!list.n && !overlay_find(&list, 0, NULL), "an empty list");
    RomIndex x = game_index();
    overlay_add(&list, &(Overlay){.file = ROM_NONE, .name = "only", .path = "p"});
    CHECK(overlay_number(&list, &x) == 1 && list.at[0].file == x.n, "a list of one added file");
    overlay_free(&list);
    uint64_t s = 20261225;
    for (int i = 0; i < 400; i++) round_of(&s);
    return t_result("overlay");
}
