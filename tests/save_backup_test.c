// The save backups (runtime/save_backup.c, built into this file) with a clock and settings of the test's own.
#include "platform/platform.h"
#define T_HOST
#include "files_test.h"

#define ONE_HASH "1b46dbad7c972ad6998401fae9cb2fa26b2938658a8e1b71196349b1f4572a72"   // the Companion's (saves.py tree_hash) of a save whose slot_00/progress.sav says "one"
static uint64_t clock_ms;
static uint64_t t_time(void) { return clock_ms * 1000000u; }
static int commits = 3, starts = 10, list_fails;
int cfg_int(const char *name) { return !strcmp(name, "TOTK_SAVE_BACKUPS") ? commits : !strcmp(name, "TOTK_SAVE_BOOT_BACKUPS") ? starts : -99; }
#include "dirtree.h"
static int t_list(const char *p, TreeList *l) { return list_fails && strstr(p, "store") ? (*l = (TreeList){0}, PLAT_FS_ERROR) : tree_list(p, l); }
static int cut;   // a deletion is cut off after its first file, as when the process ends there
static int t_delete(const char *p, int wait, char **stuck) {
    char *first = tree_join(p, "manifest.json");
    int error = !cut || !strstr(p, "store") ? tree_delete(p, wait, stuck) : tree_exists(first) ? tree_delete(first, 0, NULL), PLAT_FS_ERROR : PLAT_FS_OK;
    free(first);
    return error;
}
#define tree_delete t_delete
#define plat_unix_time_ns t_time
#define tree_list t_list
#include "save_backup.c"
#undef plat_unix_time_ns
#undef tree_list
#undef tree_delete

static char top[1000], folder[1100], staging[1100];
static BackupStore store = {folder, "00000000000000020000000000000001", "1.4.3"};
static char *at(const char *name) {
    static char p[8][1300];
    static int k;
    snprintf(p[k = (k + 1) % 8], sizeof *p, "%s/%s", top, name);
    return p[k];
}
static void save(const char *name, const char *text) {
    char p[300];
    CHECK(!tree_make(at((snprintf(p, sizeof p, "%s/slot_00", name), p))), "make");
    CHECK(plat_file_write(at((snprintf(p, sizeof p, "%s/slot_00/progress.sav", name), p)), text, strlen(text)), "write");
}
static int by_name_order(const void *a, const void *b) { return strcmp(((const TreeEntry *)a)->name, ((const TreeEntry *)b)->name); }
// The names in the store, sorted as text, with a space after each.
static const char *names(void) {
    static char all[4096];
    TreeList l;
    *all = 0;
    tree_list(folder, &l);
    if (l.count) qsort(l.entry, (size_t)l.count, sizeof *l.entry, by_name_order);
    for (int i = 0; i < l.count; i++) strcat(all, l.entry[i].name), strcat(all, " ");
    tree_list_free(&l);
    return all;
}
static char *manifest(const char *name) {   // of a backup; malloc'd
    char p[200];
    uint64_t size;
    snprintf(p, sizeof p, "store/%s/manifest.json", name);
    char *text = (char *)plat_file_read(at(p), &size);
    CHECK(text, "no manifest in %s", name);
    return text ? text : strdup("");
}
static void empty(void) { CHECK(!tree_delete(folder, 0, NULL) && !tree_make(folder), "empty the store"); }
static int take(const char *text) { return save("old", text), save_backup_take(&store, at("old")); }

static void the_names(void) {
    static const struct { const char *name; int kind, bare; unsigned long long number; } t[] = {
        {"20240229-235959-999", BACKUP_COMMIT, 1, 0},          {"20240229-235959-999-1", BACKUP_COMMIT, 1, 1},
        {"20240229-235959-999-001", BACKUP_COMMIT, 1, 1},      {"20240229-235959-999-commit", BACKUP_COMMIT, 0, 0},
        {"20240229-235959-999-001-boot", BACKUP_START, 0, 1},  {"20240229-235959-999-1000-commit", BACKUP_COMMIT, 0, 1000},
        {"20000229-000000-000-manual", BACKUP_KEPT, 0, 0},     {"20000101-000000-000-pre-edit", BACKUP_KEPT, 0, 0},
        {"20000101-000000-000-pre-import", BACKUP_KEPT, 0, 0}, {"20000101-000000-000-pre-restore", BACKUP_KEPT, 0, 0},
        {"20000101-000000-000-007-pre-update", BACKUP_KEPT, 0, 7}, {"20241231-000000-000", BACKUP_COMMIT, 1, 0},
        {"20240430-000000-000", BACKUP_COMMIT, 1, 0},          {"20240831-000000-000", BACKUP_COMMIT, 1, 0},
        {"20230229-235959-999", 0, 0, 0}, {"21000229-000000-000", 0, 0, 0}, {"20240431-000000-000", 0, 0, 0}, {"20240931-000000-000", 0, 0, 0},
        {"20241131-000000-000", 0, 0, 0}, {"20240732-000000-000", 0, 0, 0}, {"20240700-000000-000", 0, 0, 0}, {"20241301-000000-000", 0, 0, 0},
        {"20240001-000000-000", 0, 0, 0}, {"00000101-000000-000", 0, 0, 0}, {"20240101-240000-000", 0, 0, 0}, {"20240101-006000-000", 0, 0, 0},
        {"20240101-000060-000", 0, 0, 0}, {"20240229-235959-999-", 0, 0, 0}, {"20240229-235959-999-000", 0, 0, 0}, {"20240229-235959-999-0", 0, 0, 0},
        {"20240229-235959-999-01", 0, 0, 0}, {"20240229-235959-999-0001", 0, 0, 0}, {"20240229-235959-999-1-", 0, 0, 0}, {"20240229-235959-999-other", 0, 0, 0},
        {"20240229-235959-999-commit2", 0, 0, 0}, {"20240229-235959-999-1234567890123456789", 0, 0, 0}, {"20240229-235959-99", 0, 0, 0},
        {"20240229_235959-999", 0, 0, 0}, {"1-before-update", 0, 0, 0}, {"", 0, 0, 0}, {"20240229-235959-999commit", 0, 0, 0}, {"-0240229-235959-999", 0, 0, 0},
    };
    for (size_t i = 0; i < sizeof t / sizeof *t; i++) {
        BackupName n = save_backup_name(t[i].name);
        CHECK(n.kind == t[i].kind && n.bare == t[i].bare && (!n.kind || n.number == t[i].number), "%s: %d %d %llu", t[i].name, n.kind, n.bare, n.number);
    }
    static const char *const order[] = {"20240229-235959-999-boot", "20240229-235959-999-commit", "20240229-235959-999-9", "20240229-235959-999-010",
                                        "20240229-235959-999-99999", "20240229-235959-999-100000", "20240301-000000-000"};
    for (int i = 0; i < 7; i++)
        for (int j = 0; j < 7; j++) CHECK((save_backup_order(order[i], order[j]) > 0) == (i > j) && (save_backup_order(order[i], order[j]) == 0) == (i == j), "%s %s", order[i], order[j]);
    CHECK(!strcmp(save_backup_game(110), "1.1.0") && !strcmp(save_backup_game(121), "1.2.1") && !strcmp(save_backup_game(143), "1.4.3") &&
          !strcmp(save_backup_game(100), "unknown"), "game versions");
}

static void commit_backups(void) {
    empty();
    CHECK(take("one") && !tree_exists(at("old")) && !strcmp(names(), "20260131-235959-123-commit "), "%s", names());
    char *text = manifest("20260131-235959-123-commit");
    CHECK(!strcmp(text, "{\n  \"format\": 1,\n  \"reason\": \"commit\",\n  \"created_utc\": \"2026-01-31T23:59:59.123Z\",\n"
                                "  \"user\": \"00000000000000020000000000000001\",\n  \"game_version\": \"1.4.3\",\n  \"hash\": \"" ONE_HASH "\",\n"
                                "  \"files\": 1,\n  \"size\": 3\n}\n"), "%s", text);
    free(text);
    CHECK(take("two") && !strcmp(names(), "20260131-235959-123-001-commit 20260131-235959-123-commit "), "in the same ms: %s", names());
    CHECK(plat_file_write(at("store/20260131-235959-123-002-commit"), "x", 1) && take("two") && strstr(names(), "123-003-commit "), "a name that is taken: %s", names());
    empty(), take("one"), take("two");
    clock_ms -= 86400000;   // the clock went back
    CHECK(take("three") && strstr(names(), "123-002-commit "), "%s", names());
    clock_ms += 2 * 86400000;
    CHECK(!tree_make(at("store/20200101-000000-000")) && !tree_make(at("store/20200101-000000-000-manual")) && !tree_make(at("store/20200101-000000-000-boot")) &&
          !tree_make(at("store/1-before-update")) && !tree_make(at("store/20290101-000000-000-pre-edit")), "others");
    CHECK(take("four") && !strcmp(names(), "1-before-update 20200101-000000-000-boot 20200101-000000-000-manual 20260131-235959-123-001-commit 20260131-235959-123-002-commit "
                                           "20260201-235959-123-commit 20290101-000000-000-pre-edit "), "only the oldest commit backups go: %s", names());
    commits = 1;
    CHECK(take("five") && !strcmp(names(), "1-before-update 20200101-000000-000-boot 20200101-000000-000-manual 20260201-235959-123-001-commit 20290101-000000-000-pre-edit "), "%s", names());
    commits = 0;   // no number of backups means 3, as an empty setting does
    CHECK(take("six") && take("seven") && take("eight") && strstr(names(), "123-002-commit") && !strstr(names(), "123-001-commit"), "%s", names());
    commits = 3;
    char was[4096];
    strcpy(was, names());
    list_fails = 1;
    CHECK(!take("nine") && tree_exists(at("old/slot_00/progress.sav")), "a store that cannot be listed gets nothing");
    list_fails = 0;
    CHECK(!strcmp(was, names()), "and loses nothing");
    cut = 1;
    CHECK(take("nine") && strstr(names(), ".deleted "), "%s", names());
    TreeList l;
    tree_list(folder, &l);
    for (int i = 0; i < l.count; i++) if (save_backup_name(l.entry[i].name).kind == BACKUP_COMMIT) free(manifest(l.entry[i].name));   // checks it is there
    tree_list_free(&l);
    cut = 0;
    CHECK(take("nine and a half") && !strstr(names(), ".deleted "), "what is left of it goes with the next: %s", names());
    CHECK(!tree_delete(folder, 0, NULL) && take("ten") && strstr(names(), "commit "), "a store the player deleted is made again");
}

static int start(const char *text) {   // 1 when a backup was made
    char was[4096];
    strcpy(was, names());
    if (text) save("save", text);
    save_backup_start(&store, at("save"), staging);
    CHECK(!tree_exists(staging), "staging is gone");
    return strcmp(was, names()) != 0;
}

static void start_backups(void) {
    empty();
    CHECK(start("one") && !strcmp(names(), "20260201-235959-123-boot "), "%s", names());
    clock_ms += 1000;
    CHECK(!start("one") && !start(NULL), "the same save again");
    CHECK(!tree_make(at("store/.deleted/slot_00")) && start(NULL) && !strstr(names(), ".deleted"), "a start clears away what is left of a deleted backup");
    CHECK(plat_fs_links(at("save/slot_00/progress.sav")) == 2, "the backup's files are the save's");
    plat_fs_unlink(at("save/slot_00/progress.sav"));
    CHECK(start("ONE") && start("one") && !start("one"), "another save, and the first one again");
    CHECK(take("one") && !start("one") && take("two") && start("one") && start("two"), "the newest backup decides, whatever made it: %s", names());

    // backups that do not count: another user's, one with no whole manifest; an old one without a reason is read itself
    empty();
    store.user = "00000000000000090000000000000009";
    CHECK(start("one"), "his");
    store.user = "00000000000000020000000000000001";
    CHECK(start("one") && !start("one"), "mine");
    clock_ms += 1000;
    store.user = "00000000000000090000000000000009";
    CHECK(take("two"), "his is the newest");
    store.user = "00000000000000020000000000000001";
    CHECK(!start("one"), "but mine is still the same");
    empty();
    save("store/20270101-000000-000", "one");
    CHECK(!start("one") && start("two"), "a backup of an old build");
    empty();
    save("store/20270101-000000-000-manual", "one");
    CHECK(start("one"), "one without a manifest");
    static const char *const broken[] = {"{\n  \"format\": 2,\n  \"hash\": \"" ONE_HASH "\"\n}\n", "{ \"format\": 1, \"hash\": \"123\" }", "", "{ \"format\": 1, \"hash\": "};
    for (int i = 0; i < 4; i++) {
        empty(), save("store/20270101-000000-000-manual", "one");
        plat_file_write(at("store/20270101-000000-000-manual/manifest.json"), broken[i], strlen(broken[i]));
        CHECK(start("one"), "broken manifest %d", i);
        save("store/20280101-000000-000-manual", "one");
        plat_file_write(at("store/20280101-000000-000-manual/manifest.json"), broken[i], strlen(broken[i]));
        CHECK(!start("one"), "broken manifest %d does not hide the whole backup before it", i);
    }
    // the Companion's: another order, more keys, any version of the game
    static const char *const whole[] = {"{\"format\": 1, \"hashes\": \"1\", \"hash\": \"" ONE_HASH "\"}",
                                        "{\"hash\":\"" ONE_HASH "\",\"note\":\"format\",\"user\" : \"00000000000000020000000000000001\",\"format\" : 1}",
                                        "{\n  \"format\": 1,\n  \"game_version\": \"unknown\",\n  \"hash\": \"" ONE_HASH "\"\n}\n",
                                        "{\n  \"format\": 1,\n  \"game_version\": \"1.1.0\",\n  \"hash\": \"" ONE_HASH "\"\n}\n"};
    for (int i = 0; i < 4; i++) {
        empty(), save("store/20270101-000000-000-manual", "other bytes, so only the manifest can say it");
        plat_file_write(at("store/20270101-000000-000-manual/manifest.json"), whole[i], strlen(whole[i]));
        CHECK(!start("one"), "manifest %d", i);
    }

    // how many stay, none at all, an empty save, what a start that ended early left
    empty(), starts = 2;
    save("staging", "half");
    CHECK(take("a") && start("b") && start("c") && start("d") && strstr(names(), "-commit ") && !strstr(names(), "123-001-boot") && strstr(names(), "123-002-boot") && strstr(names(), "123-003-boot"),
          "%s", names());
    starts = 0;
    save("staging", "half");
    CHECK(!start("e"), "no backups at a start");
    starts = 10;
    CHECK(!tree_delete(at("save"), 0, NULL) && !start(NULL) && !tree_make(at("save")) && !start(NULL), "no save, an empty one");
    list_fails = 1;
    CHECK(!start("f"), "a store that cannot be listed");
    list_fails = 0;
    store.game = save_backup_game(110);
    empty();
    CHECK(start("g"), "a start on 1.1.0");
    char name[100];
    snprintf(name, sizeof name, "%.*s", (int)strcspn(names(), " "), names());
    char *text = manifest(name);
    CHECK(strstr(text, "\"game_version\": \"1.1.0\"") && strstr(text, "\"reason\": \"boot\""), "%s", text);
    free(text);
}

int main(void) {
    CHECK(plat_exe_path(top, sizeof top), "the test's folder");
    char *end = plat_last_sep(top);
    strcpy(end ? end + 1 : top, "save_backup");
    snprintf(folder, sizeof folder, "%s/store", top), snprintf(staging, sizeof staging, "%s/staging", top);
    clock_ms = 1769903999123;   // 2026-01-31 23:59:59.123
    the_names();
    commit_backups();
    start_backups();
    return t_result("save backups");
}
