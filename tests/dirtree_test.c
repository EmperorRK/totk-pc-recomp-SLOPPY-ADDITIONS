// Whole folders (runtime/dirtree.c, built into this file, its disk calls able to fail).
#ifndef _WIN32
#define _GNU_SOURCE
#include <unistd.h>
#endif
#include "platform/platform.h"
#define T_HOST
#include "files_test.h"

static const char *refuse;   // a disk change fails while its path holds this
static int refusals, slept, renames = -1;
static int no(const char *path) { return refuse && strstr(path, refuse) && ++refusals; }
static int t_link(const char *a, const char *b) { return no(b) ? PLAT_FS_XDEV : plat_fs_link(a, b); }
static int t_unlink(const char *p) { return no(p) ? PLAT_FS_BUSY : plat_fs_unlink(p); }
static int t_rename(const char *a, const char *b, int d) { return no(a) && (renames < 0 || renames-- > 0) ? PLAT_FS_BUSY : plat_fs_rename(a, b, d); }
static const char *cut;   // the listing of this folder breaks off after its first entry
static int (*cut_cb)(const char *, int, uint64_t, void *);
static int cut_one(const char *n, int k, uint64_t s, void *c) { return cut_cb(n, k, s, c), 0; }
static int t_list(const char *p, int (*cb)(const char *, int, uint64_t, void *), void *c) {
    if (!cut || !strstr(p, cut)) return plat_fs_list(p, cb, c);
    cut_cb = cb, plat_fs_list(p, cut_one, c);
    return PLAT_FS_ERROR;
}
static void t_sleep(uint32_t ms) { slept += (int)ms; }
#define plat_fs_link t_link
#define plat_fs_unlink t_unlink
#define plat_fs_rename t_rename
#define plat_sleep_ms t_sleep
#define plat_fs_list t_list
#include "dirtree.c"
#undef plat_fs_link
#undef plat_fs_unlink
#undef plat_fs_rename
#undef plat_sleep_ms
#undef plat_fs_list

static char top[1000];
static char *at(const char *name) {   // a path below the test's folder; a few at a time
    static char p[8][1300];
    static int k;
    snprintf(p[k = (k + 1) % 8], sizeof *p, "%s/%s", top, name);
    return p[k];
}
static void put(const char *name, const void *data, size_t n) {
    char *p = at(name), *end = strrchr(p, '/');
    *end = 0, CHECK(!tree_make(p), "%s", p), *end = '/';
    plat_fs_unlink(p);
    CHECK(plat_file_write(p, data, n), "write %s", p);
}
static int holds(const char *name, const void *data, size_t n) {
    uint64_t size = 0;
    uint8_t *b = plat_file_read(at(name), &size);
    int same = n ? b && size == n && !memcmp(b, data, n) : plat_file_size(at(name)) == 0;
    free(b);
    return same;
}
static int links(const char *name) { return plat_fs_links(at(name)); }
static void folder_link(const char *name, const char *to) {
#ifdef _WIN32
    char c[2700];
    snprintf(c, sizeof c, "mklink /J \"%s\" \"%s\" >nul", at(name), at(to));
    for (char *p = c + 10; *p; p++) if (*p == '/') *p = '\\';
    CHECK(!system(c), "%s", c);
#else
    CHECK(!symlink(at(to), at(name)), "link %s", name);
#endif
}

static void a_save(const char *name) {
    static uint8_t b[5120];
    char p[200];
    for (int i = 0; i < 5120; i++) b[i] = (uint8_t)i;
#define PUT(file, data, n) snprintf(p, sizeof p, "%s/%s", name, file), put(p, data, n)
    PUT("slot_00/progress.sav", b, sizeof b);
    PUT("slot_00/empty.sav", "", 0);
    PUT("slot_00/manifest.json", "inner", 5);
    PUT("album/deep/B", "b", 1);
    PUT("album/a", "a", 1);
    PUT("Zed", "z", 1);
}

int main(void) {
    CHECK(plat_exe_path(top, sizeof top), "the test's folder");
    char *end = plat_last_sep(top);
    strcpy(end ? end + 1 : top, "dirtree");
    CHECK(!tree_make(at("one/two/three")) && plat_fs_is_dir(at("one/two/three")) && !tree_make(at("one/two/three/")), "make");
    put("file", "x", 1);
    CHECK(tree_make(at("file")) && tree_make(at("file/below")) && !plat_fs_is_dir(at("file")), "a file is no folder");
    folder_link("to one", "one"), CHECK(!tree_make(at("gone")), "gone"), folder_link("to nothing", "gone"), plat_fs_rmdir(at("gone"));
    CHECK(!tree_make(at("to one")) && !tree_make(at("to one/new")) && plat_fs_is_dir(at("one/new")) && plat_fs_kind(at("to one")) == PLAT_FS_LINK, "a link to a folder is one");
    CHECK(tree_make(at("to nothing")) && tree_exists(at("to nothing")), "a link to nothing is not, but something is there");

    // the hash: the number is the Companion's own for these files (saves.py tree_hash)
    a_save("a");
    put("a/manifest.json", "x", 1), put("a/label.txt", "x", 1);
    TreeHash h, g;
    CHECK(!tree_hash(at("a"), &h) && !strcmp(h.hex, "1339cc64f45ac6bc2ab566aba9f6b07b1ebdfbd632edcece552db3f2e36ee48c") && h.files == 6 && h.bytes == 5128,
          "%s %d files %llu bytes", h.hex, h.files, (unsigned long long)h.bytes);
    CHECK(tree_hash(at("nothing"), &g) && !*g.hex, "hash of nothing");
    plat_fs_unlink(at("a/manifest.json")), plat_fs_unlink(at("a/label.txt"));

    // copies
    TreeCopy c = {.durable = 1};
    CHECK(!tree_copy(at("a"), at("b"), &c) && c.files == 6 && !c.equal && !c.same && c.written == 5128 && !strcmp(c.changed, "album"), "copy: %d %d %d %s", c.files, c.equal, c.same, c.changed);
    CHECK(!tree_hash(at("b"), &g) && !strcmp(g.hex, h.hex) && links("b/Zed") == 1, "a copy holds the same");
    CHECK(tree_copy(at("a"), at("b"), &c) == PLAT_FS_EXISTS && tree_copy(at("none"), at("b2"), &c) && !tree_exists(at("b2")), "not over a folder, not of nothing");
    c.like = at("b");
    char like[1300];
    strcpy(like, at("b")), c.like = like;
    CHECK(!tree_copy(at("a"), at("c"), &c) && c.same && c.equal == 6 && !c.written && !*c.changed && links("c/Zed") == 2 && links("a/Zed") == 1, "links");
    put("a/slot_00/progress.sav", "new", 3);
    CHECK(!tree_copy(at("a"), at("d"), &c) && !c.same && c.equal == 5 && c.written == 3 && !strcmp(c.changed, "slot_00") && links("d/slot_00/progress.sav") == 1, "one changed file: %d %s", c.equal, c.changed);
    put("a/slot_00/progress.sav", "", 0);   // the same bytes, another size
    CHECK(!tree_copy(at("a"), at("e"), &c) && c.equal == 5, "a shorter file");
    static uint8_t big[(3 << 20) + 5];   // more than one piece, the last byte apart
    a_save("a"), put("a/big", big, sizeof big), put("b/big", big, sizeof big);
    CHECK(!tree_copy(at("a"), at("f"), &c) && c.same && c.equal == 7, "a big file");
    big[sizeof big - 1] = 1, put("a/big", big, sizeof big);
    CHECK(!tree_copy(at("a"), at("g"), &c) && c.equal == 6 && holds("g/big", big, sizeof big) && c.written == sizeof big, "its last byte");
    CHECK(!*c.changed, "a file at the top is in no folder");
    plat_fs_unlink(at("a/big"));
    CHECK(!tree_copy(at("a"), at("i"), &c) && c.equal == c.files && !c.same, "a file less than before is not the same");
    plat_fs_unlink(at("b/big"));
    CHECK(!plat_fs_mkdir(at("a/room")) && !tree_copy(at("a"), at("j"), &c) && !c.same && plat_fs_is_dir(at("j/room")), "an empty folder more");
    CHECK(!plat_fs_mkdir(at("b/room")) && !tree_copy(at("a"), at("k"), &c) && c.same, "and in both");
    refuse = "/l/";
    CHECK(!tree_copy(at("a"), at("l"), &c) && c.same && c.equal == 6 && c.written == 5128 && links("l/Zed") == 1, "equal files that cannot be linked are copied");
    refuse = NULL;
    CHECK(!plat_fs_rename(at("a/album/a"), at("a/album/c"), 0) && !tree_copy(at("a"), at("k2"), &c) && !c.same && c.equal == 5, "as many files, one under another name");
    CHECK(!plat_fs_rename(at("a/album/c"), at("a/album/a"), 0), "back");
    folder_link("a/away", "one");
    CHECK(!tree_copy(at("a"), at("m"), &c) && c.same && !tree_exists(at("m/away")), "links stay out of copies");
    CHECK(!tree_hash(at("a"), &g) && !strcmp(g.hex, h.hex), "and of the hash");

    // match
    put("n/slot_00/progress.sav", "old", 3), put("n/gone/x", "x", 1), put("n/album", "a file here", 11), put("n/Zed/x", "x", 1);
    folder_link("n/room", "one");
    CHECK(!tree_match(at("a"), at("n"), 1) && !tree_hash(at("n"), &g) && !strcmp(g.hex, h.hex) && !tree_exists(at("n/gone")) && plat_fs_kind(at("n/room")) == PLAT_FS_DIR &&
          plat_fs_is_dir(at("one/two/three")), "match");
    uint64_t was[2] = {0}, now[2] = {0};
    PlatFileId id;
    plat_fs_unlink(at("n/Zed")), put("n/Zed", "z", 1);   // the same bytes, a file of its own
    PlatFile *f = plat_file_open(at("n/Zed"));
    CHECK(f && plat_file_id(f, &id), "id"), was[0] = id.file_id, plat_file_close(f);
    CHECK(!tree_match(at("a"), at("n"), 1) && (f = plat_file_open(at("n/Zed"))) && plat_file_id(f, &id) && (now[0] = id.file_id) == was[0], "what is equal stays");
    plat_file_close(f);
    put("a/Zed", "Z", 1), refuse = "n/Zed";
    CHECK(tree_match(at("a"), at("n"), 1) && holds("n/Zed", "z", 1), "a file that cannot be replaced is told");
    refuse = NULL;
    CHECK(tree_match(at("none"), at("n"), 1) && holds("n/Zed", "z", 1), "a folder that is not there empties nothing");

    // a listing that breaks off is no listing
    TreeList part;
    cut = "a/slot_00";
    CHECK(tree_list(at("a/slot_00"), &part) == PLAT_FS_ERROR && !part.count && !part.entry, "nothing of it is told");
    CHECK(tree_copy(at("a"), at("o"), &c) && tree_hash(at("a"), &g) && !*g.hex && tree_match(at("a"), at("n"), 1) && tree_exists(at("n/slot_00/empty.sav")), "copies, hashes and matches fail");
    CHECK(tree_delete(at("a/slot_00"), 0, NULL) && tree_exists(at("a/slot_00/progress.sav")), "nothing is deleted by it");
    cut = NULL;

    // delete: links are not followed, a held file is waited for and named, the rest goes
    char *stuck = "x";
    CHECK(!tree_delete(at("nothing"), 0, &stuck) && !stuck, "nothing to delete");
    folder_link("m/away", "one");
    put("m/ro/file", "x", 1);
    CHECK(plat_file_set_readonly(at("m/ro/file"), 1) && !tree_delete(at("m"), 0, &stuck) && !stuck && !tree_exists(at("m")) && plat_fs_is_dir(at("one/two/three")), "delete");
    refuse = "deep/B", refusals = slept = 0;
    CHECK(tree_delete(at("n"), 200, &stuck) && stuck && !strcmp(stuck, at("n/album/deep/B")) && refusals == 5 && slept == 200, "%s, %d tries, %d ms", stuck, refusals, slept);
    CHECK(!tree_exists(at("n/slot_00")) && !tree_exists(at("n/album/a")) && tree_exists(at("n/album/deep/B")), "what can go went");
    free(stuck);
    refuse = "one", renames = 3, slept = 0;
    CHECK(!tree_move(at("one"), at("two"), 1000) && slept == 150 && tree_exists(at("two")), "a move waits: %d ms", slept);
    refuse = "two", renames = -1, slept = refusals = 0;
    CHECK(tree_move(at("two"), at("three"), 100) == PLAT_FS_BUSY && refusals == 3 && tree_exists(at("two")), "and gives up: %d", refusals);
    refuse = NULL, slept = 0;
    CHECK(tree_move(at("two"), at("a"), 1000) == PLAT_FS_EXISTS && !slept && tree_move(at("none"), at("q"), 1000) == PLAT_FS_NOT_FOUND && !slept, "no wait for what waiting cannot help");
    TreeList l;
    CHECK(!tree_list(at("a"), &l) && l.count == 5, "%d entries", l.count);
    tree_list_free(&l);
    CHECK(tree_list(at("none"), &l) && !l.count && !l.entry, "no folder");
    return t_result("whole folders");
}
