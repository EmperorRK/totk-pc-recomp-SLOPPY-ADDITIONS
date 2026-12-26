// totk.exe --probe-mods: the mod list (mods.h) on the real file system and with the real patch sets of patches.c. It
// makes folders of mods in mods-probe/ next to totk.exe, looks at what the scan says about them and removes them
// again. The rules in detail are checked without the game by tests/mods_list_check.py. Also runs layout_probe.c.
// Needs no game files.
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "cfg.h"
#include "fnv.h"
#include "host.h"
#include "mods.h"
#include "platform/platform.h"
#include "plugin_writes.h"
#include "texpacks.h"

static int failures;
static void check(int ok, const char *what) {
    if (ok) return;
    failures++;
    fprintf(stderr, "FAIL mods: %s\n", what);
}
static int same(const char *a, const char *b) { return a && b && !strcmp(a, b); }

// ---- folders
// Makes the file `name` in folder, or the folder `name` when it ends in '/'. Every file holds "probe".
static void put(const char *folder, const char *name) {
    char path[2048];
    int n = snprintf(path, sizeof path, "%s/%s", folder, name);
    while (n > 0 && path[n - 1] != '/') n--;
    path[n - 1] = 0;
    plat_file_mkdir_p(path);
    path[n - 1] = '/';
    if (path[n]) plat_file_write(path, "probe", 5);
}

static void remove_tree(const char *folder);
static int remove_entry(const char *name, int kind, uint64_t size, void *folder) {
    char path[2048];
    (void)size;
    snprintf(path, sizeof path, "%s/%s", (const char *)folder, name);
    if (kind == PLAT_FS_DIR) remove_tree(path);
    else plat_fs_unlink(path);
    return 1;
}
static void remove_tree(const char *folder) {
    plat_fs_list(folder, remove_entry, (void *)folder);
    plat_fs_rmdir(folder);
}

// ---- a scan
// The text of the setup's lists (build-cache/exefs.status, exefs.data, plugins.status) for the mods of a scene.
typedef struct { char text[2048]; size_t n; } List;
static void add(List *l, const char *file, const char *form, ...) {
    va_list args;
    l->n += (size_t)snprintf(l->text + l->n, sizeof l->text - l->n, "%08X\t%08X\t", fnv(file, strlen(file)), fnv("probe", 5));
    va_start(args, form);
    l->n += (size_t)vsnprintf(l->text + l->n, sizeof l->text - l->n, form, args);
    va_end(args);
}

// <mod><folder>/<build id of the game's main>.ips
static const char *ips(char out[192], const char *in) {
    const char *id = mods_main_build_id();
    snprintf(out, 192, "%s/%s.ips", in, *id ? id : "0");
    return out;
}

static void scan(const char *root, const char *order, const char *off, const char *no_code) {
    cfg_set("TOTK_MODS_DIR", root);
    cfg_set("TOTK_MODS_ORDER", order);
    cfg_set("TOTK_MODS_DISABLED", off);
    cfg_set("TOTK_MODS_NO_CODE", no_code);
    mods_rescan();
    mods_scan();
}

static ModInfo *by_name(const char *name) {
    for (int i = 0; i < mods_count(); i++)
        if (same(mods_at(i)->name, name)) return mods_at(i);
    return NULL;
}

// What the scan found, in one line: the parts (r RomFS, e ExeFS patches, s code modules, c cheats), what stands against
// using the mod, and whatever else is not empty.
static void expect(const char *root, const char *name, const char *want) {
    static const char *const problem[] = {
        [MOD_OK] = "ok", [MOD_EMPTY] = "empty", [MOD_PLUGIN] = "plugin", [MOD_EXEFS_LATER] = "later",
        [MOD_EXEFS_UNSUPPORTED] = "unsupported", [MOD_EXEFS_OTHER] = "other version", [MOD_BAD_NAME] = "name",
        [MOD_MERGE_LATER] = "merge", [MOD_PARTS_LATER] = "parts", [MOD_PACKED] = "packed",
    };
    const ModInfo *m = by_name(name);
    char got[1024] = "not in the list";
    if (m) {
        int n = snprintf(got, sizeof got, "%s%s%s%s %s", m->kind & MOD_ROMFS ? "r" : "", m->kind & MOD_EXEFS ? "e" : "",
                         m->kind & MOD_SUBSDK ? "s" : "", m->kind & MOD_CHEATS ? "c" : "", problem[m->problem]);
        const struct { const char *what; int count; } counts[] = {
            {"sets", m->nsets}, {"data", m->ndata}, {"hooks", m->plugin_hooks}, {"waiting", (int)m->pending},
            {"unsupported", (int)m->unsupported}, {"foreign", (int)m->other_version}, {"off", !m->enabled},
        };
        for (size_t i = 0; i < sizeof counts / sizeof *counts; i++)
            if (counts[i].count) n += snprintf(got + n, sizeof got - (size_t)n, ", %s %d", counts[i].what, counts[i].count);
        if (m->code[0]) n += snprintf(got + n, sizeof got - (size_t)n, ", code %s", m->code);
        size_t in = strlen(root) + 1 + strlen(name) + 1;
        if (strlen(m->romfs) > in && !same(m->romfs + in, "romfs"))
            snprintf(got + n, sizeof got - (size_t)n, ", in %s", m->romfs + in);
    }
    if (same(got, want)) return;
    failures++;
    fprintf(stderr, "FAIL mods: %s: \"%s\", not \"%s\"\n", name, got, want);
}

static int conflict_is(const char *winner, const char *loser, ModPart part, uint32_t count) {
    const ModConflict *c = mods_conflict_at(0);
    const ModInfo *w = by_name(winner), *l = by_name(loser);
    return mods_conflict_count() == 1 && w && l && c->winner == w->id && c->loser == l->id && c->part == part && c->count == count;
}

// ---- the kinds of folders, the order and the menu's edits
static void probe_list(const char *root) {
    static const struct { const char *name, *files[5], *want; } mods[] = {   // in the order of the list, capitals first
        {"B", {"atmosphere/contents/0100F2C0115B6000/romfs/x.bin"}, "r ok, in atmosphere/contents/0100F2C0115B6000/romfs"},
        {"A", {"romfs/x.bin"}, "r ok"},
        {"C", {"contents/0100F2C0115B6000/romfs/y.bin"}, "r ok, off 1, in contents/0100F2C0115B6000/romfs"},
        {"TKMM", {"romfslite/k.bin"}, "r ok, in romfslite"},
        {"cheats", {"cheats/0123456789ABCDEF.txt"}, "c ok"},
        {"cheats too", {"romfs/l.bin", "cheats/0123456789ABCDEF.txt", "exefs/main.npdm"}, "rc ok"},
        {"empty", {"romfs/"}, " empty"},
        {"module", {"exefs/subsdk9"}, "s later, waiting 1"},
        {"module too", {"romfs/h.bin", "exefs/subsdk9"}, "rs later, waiting 1"},
        {"new main", {"romfs/i.bin", "exefs/main"}, "rs plugin, code main"},
        {"other patch", {"exefs/main.pchtxt"}, "e other version, foreign 1"},
        {"other patch too", {"romfs/z.bin", "exefs/1234.ips"}, "re ok, foreign 1"},
        {"packed.zip", {""}, " packed"},
        {"parts", {"RomfsLiteEX/TKMM001/a.bin", "RomfsLiteEX/TKMM002/b.bin", "exefs/subsdk2", "romfs/old.bin"}, NULL},
        {"patch", {NULL}, "e later, waiting 1"},
        {"\xD0\x96", {"romfs/u.bin"}, "r ok"},
    };
    enum { N = sizeof mods / sizeof *mods };
    char path[256], file[192];
    for (int i = 0; i < N; i++)
        for (int k = 0; k < 5 && mods[i].files[k]; k++) {
            snprintf(path, sizeof path, "%s%s%s", mods[i].name, *mods[i].files[k] ? "/" : "", mods[i].files[k]);
            put(root, path);
        }
    put(root, ips(file, "patch/atmosphere/exefs_patches/x"));
    put(root, ".texpack-import-123/romfs/TexToGo/pending.txtg");   // a texture pack being copied in: no mod yet
    scan(root, "B|A|Gone", "C", "");
    int ordered = mods_count() == N;
    for (int i = 0; ordered && i < N; i++) ordered = same(mods_at(i)->name, mods[i].name);
    check(ordered, "every folder and archive once: the named ones first, the rest by name");
    if (!ordered) return;
    for (int i = 0; i < N; i++)
        if (mods[i].want) expect(root, mods[i].name, mods[i].want);
    const ModInfo *parts = by_name("parts");
    uint32_t key = 0;
    check(parts->problem == MOD_PARTS_LATER && !parts->romfs[0] && !parts->pending, "RomfsLiteEX parts wait for the setup");
    check(mods_merge_pending(&key) >= 1 && key, "and ask for it");
    check(!mods_changed(), "nothing changed yet");

    mods_move(0, -1);
    mods_move(N - 1, 1);
    check(!mods_changed(), "no mod moves past an end");
    mods_move(1, -1);
    check(same(mods_at(0)->name, "A") && same(mods_at(1)->name, "B") && mods_changed(), "A moves above B");
    const char *order = cfg_get("TOTK_MODS_ORDER");
    check(order && !strncmp(order, "A|B|C|TKMM|cheats|", 18) && !strstr(order, "Gone"), "the order is written, without the lost name");
    mods_set_enabled(2, 1);
    const char *off = cfg_get("TOTK_MODS_DISABLED");
    check(mods_at(2)->enabled && !(off && *off), "C switched on");
    mods_set_enabled(0, 0);
    check(same(cfg_get("TOTK_MODS_DISABLED"), "A"), "A switched off");
    mods_set_no_code(9, 1);
    check(same(cfg_get("TOTK_MODS_NO_CODE"), "new main"), "a mod used without its code");
}

static void probe_texture_packs(const char *root) {   // the online room leaves out mods that only change textures
    static const struct { const char *files[3]; int only; } packs[] = {
        {{"TexToGo/a.txtg"}, 1},
        {{"TexToGo/a.txtg", "System/HeapSize/h.zs", "System/Resource/r.zs"}, 1},
        {{"System/Resource/r.zs"}, 0},
        {{"TexToGo/a.txtg", "System/Other/o.zs"}, 0},
        {{"TexToGo/a.txtg", "System/loose.zs"}, 0},
        {{"TexToGo/a.txtg", "Pack/p.zs"}, 0},
    };
    for (size_t i = 0; i < sizeof packs / sizeof *packs; i++) {
        char pack[1100];
        snprintf(pack, sizeof pack, "%s/%zu", root, i);
        for (int k = 0; k < 3 && packs[i].files[k]; k++) put(pack, packs[i].files[k]);
        check(texpacks_only(pack) == packs[i].only, "textures and nothing else");
    }
}

// ---- data the patch files write into main
static int store(uint64_t at, const uint8_t *bytes, int n) {
    memcpy((void *)(uintptr_t)at, bytes, (size_t)n);
    return 1;
}

static void probe_data(const char *root) {
    enum { LOW, HIGH, WORDS, GAP, BELOW, FILES };   // HIGH writes one of LOW's bytes; BELOW writes into code
    static const char *const in[FILES] = {"Low/exefs", "High/exefs", "Words/exefs", "Gap/exefs", "Below/exefs"};
    static const int size[FILES] = {4, 1, 8, 4, 1};
    char file[FILES][192];
    List status = {0}, data = {0};
    for (int i = 0; i < FILES; i++) {
        put(root, ips(file[i], in[i]));
        add(&status, file[i], "data\t-\tdata %d\n", size[i]);
    }
    add(&data, file[LOW], "10\t41424344\n");
    add(&data, file[HIGH], "11\tEE\n");
    add(&data, file[WORDS], "18\t0800000000000000\tbase\r\n");   // an address of main, for the linker to move
    add(&data, file[GAP], "4\tC0035FD6\ttext\n");                // code into unused room before main's data
    add(&data, file[BELOW], "2\t77\n");
    mods_probe_cache(status.text, data.text);
    scan(root, "High", "", "");
    expect(root, "Low", "e ok, data 1");
    enum { MAIN = 0x40, ROOM = 0x1000 };
    uint64_t base = 0x5000000000, word;   // mapped as the game's is: on Linux the layer below knows no other memory
    check(plat_mem_reserve(base, ROOM, 0) && plat_mem_commit(base, ROOM), "room for main");
    uint8_t *main = (uint8_t *)(uintptr_t)base;
    mods_exefs_apply(base, MAIN, 8, store);
    memcpy(&word, main + 0x18, 8);
    check(!memcmp(main + 0x10, "A\xEE" "CD", 4) && conflict_is("High", "Low", MOD_PART_DATA, 1),
          "the higher mod's byte stays, and the table says so");
    check(word == base + 8, "an address moves with main");
    check(!memcmp(main + 4, "\xC0\x03\x5F\xD6", 4), "code goes into an empty gap");
    check(!main[2] && !by_name("Below")->nsets, "nothing is written into the game's code");
    const ModInfo *gap = by_name("Gap");
    check(mods_exefs_data(gap, base, MAIN, 8, NULL) == -1, "a gap that is not empty is the game's code");
    memset(main, 0, MAIN);
    check(mods_exefs_data(gap, base, MAIN, 8, NULL) == 4 && main[4] == 0xC0, "stored through the platform layer");
}

// ---- code
// Two mods on one place in main (patches.c rt_patch_picks): 0 with both, 1 with two files of B, 2 with a mod that is off.
static void probe_code(const char *root) {
    enum { OURS, A, B1, B2, C, SETS };
    static const char *const in[SETS] = {
        [A] = "A/exefs", [B1] = "B/atmosphere/exefs_patches/1", [B2] = "B/atmosphere/exefs_patches/2", [C] = "C/exefs"};
    static char name[SETS][16];
    const char *sets[SETS] = {"fps60"};
    char file[192];
    List status = {0};
    for (int i = A; i < SETS; i++) {
        put(root, ips(file, in[i]));
        add(&status, file, "code\t-\t\n");
        snprintf(name[i], sizeof name[i], "mod_%08x", fnv(file, strlen(file)));   // tools/exefs_patches.py
        sets[i] = name[i];
    }
    static const int16_t both[] = {A, B1}, one_mod[] = {B1, B2}, one_off[] = {C, A};
    static const RtPatchPick places[] = {{"main", 0x100, both, 2}, {"main", 0x200, one_mod, 2}, {"main", 0x300, one_off, 2}};
    mods_probe_cache(status.text, "");
    for (int a_first = 0; a_first < 2; a_first++) {
        scan(root, a_first ? "A|B" : "B|A", "C", "");
        rt_patch_probe_table(sets, SETS, places, 3);
        mods_exefs_apply(0, 0, 0, NULL);
        expect(root, "A", "e ok, sets 1");
        expect(root, "B", "e ok, sets 2");
        check(rt_patch_pick_winner(0) == !a_first, "the higher mod's code runs");
        check(conflict_is(a_first ? "A" : "B", a_first ? "B" : "A", MOD_PART_CODE, 1), "one conflict, only there");
        check(rt_patch_pick_winner(1) == 1, "of two files of a mod the later one runs");
        check(rt_patch_pick_winner(2) == 1 && !rt_patch_enabled(C), "a mod that is off takes no part");
        rt_patch_switch(a_first ? A : B1, 0);
        check(rt_patch_pick_winner(0) == a_first, "the other one runs once the winner is switched off");
    }
    rt_patch_probe_table(NULL, 0, NULL, 0);
}

// ---- plugins
#define HOOKS "P/exefs/subsdk9"
#define REFUSED "Half/exefs/subsdk8"
static void probe_plugins(const char *root) {
    enum { FPS60, P, HALF, PATCH, SETS };
    static char name[SETS][16];
    const char *sets[SETS] = {"fps60"};
    char file[192];
    List status = {0}, plugins = {0};
    const char *of[SETS] = {[P] = HOOKS, [HALF] = "Half/exefs/subsdk9", [PATCH] = ips(file, "Patch/exefs")};
    for (int i = P; i < SETS; i++) {
        put(root, of[i]);
        snprintf(name[i], sizeof name[i], "mod_%08x", fnv(of[i], strlen(of[i])));
        sets[i] = name[i];
    }
    put(root, "P/romfs/p.bin");
    put(root, REFUSED);
    put(root, "New/exefs/subsdk9");
    put(root, "Bad patch/romfs/u.bin");
    char bad[192];
    put(root, ips(bad, "Bad patch/exefs"));
    add(&status, file, "code\t-\t\n");
    add(&status, bad, "unsupported\t-\tit writes outside main\n");
    add(&plugins, HOOKS, "plugin\tfps60\tplugin0, 7 hooks\n");
    add(&plugins, of[HALF], "plugin\t-\tplugin1, 2 hooks\n");
    add(&plugins, REFUSED, "unsupported\t-\tthe run was refused: svc 0x1\n");
    static const int16_t both[] = {P, PATCH};
    static const RtPatchPick place = {"main", 0x100, both, 2};
    mods_probe_cache(status.text, "");
    mods_probe_plugins(plugins.text, "");
    for (int below = 0; below < 2; below++) {
        scan(root, below ? "Patch|P" : "P|Patch", "", "");
        rt_patch_probe_table(sets, SETS, &place, 1);
        rt_patch_switch(FPS60, 1);
        mods_exefs_apply(0, 0, 0, NULL);
        expect(root, "P", "rs ok, sets 1, hooks 7");
        check(rt_patch_enabled(P) && !rt_patch_enabled(FPS60), "a plugin replaces the port's own set it names");
        check(rt_patch_pick_winner(0) == below, "its hooks and patch files go by the order of the mods");
        expect(root, "New", "s later, waiting 1");
        expect(root, "Half", "s plugin, sets 1, hooks 2, code subsdk8");
        check(strstr(by_name("Half")->plugin_note, "svc 0x1") && !rt_patch_enabled(HALF),
              "a refused plugin keeps the whole mod off and says why");
        expect(root, "Bad patch", "re unsupported, unsupported 1");
    }
    // plugin_init.c found another start than the build's
    scan(root, "P|Patch", "", "");
    rt_patch_probe_table(sets, SETS, &place, 1);
    mods_exefs_apply(0, 0, 0, NULL);
    mods_plugin_off(P, "probe: it differs");
    check(!rt_patch_enabled(P) && rt_patch_pick_winner(0) == 1 && !mods_conflict_count(), "the other mod's code runs instead");
    check(same(by_name("P")->plugin_off, "probe: it differs"), "the row says why");
    scan(root, "P|Patch", "", "Half|Bad patch");
    rt_patch_probe_table(sets, SETS, &place, 1);
    mods_exefs_apply(0, 0, 0, NULL);
    check(by_name("P")->problem == MOD_EXEFS_LATER && by_name("P")->pending == 1, "the next start builds it again");
    check(by_name("Half")->problem == MOD_OK && rt_patch_enabled(HALF), "without its refused code the rest of a mod runs");
    expect(root, "Bad patch", "re ok, unsupported 1");
    rt_patch_probe_table(NULL, 0, NULL, 0);
}

// ---- layers and mod patches
// Two folder mods that ship the same pack or data file ask for the setup's merge (mods_merge.c folder_merge_conflicts), as a
// new .tkcl archive does; a shared file the merge leaves alone (audio), a texture or a mod switched off does not. Skipped
// when a merge stamp sits next to totk.exe: one that lists folders already covers them.
static void probe_folder_merge(const char *root) {
    char stamp[1100];
    if (!plat_exe_path(stamp, sizeof stamp)) return;
    char *cut = strrchr(stamp, '/'), *back = strrchr(stamp, '\\');
    if (back > cut) cut = back;
    if (!cut) return;
    strcpy(cut + 1, "build-cache/mods-merged/merge.stamp");
    if (plat_file_exists(stamp)) {
        printf("mods: folder merge check skipped: %s exists\n", stamp);
        return;
    }
    remove_tree(root);
    plat_file_mkdir_p(root);
    static const char *const files[] = {
        "A/romfs/Sound/Resource/x.bwav", "B/romfs/Sound/Resource/x.bwav",         // shared, never merged
        "A/romfs/TexToGo/x.byml.zs", "B/romfs/TexToGo/x.byml.zs",                 // textures are left out
        "A/romfs/System/Resource/ResourceSizeTable.Product.121.rsizetable.zs",
        "B/romfs/System/Resource/ResourceSizeTable.Product.121.rsizetable.zs",   // the game merges the tables
    };
    for (size_t i = 0; i < sizeof files / sizeof *files; i++) put(root, files[i]);
    cfg_set("TOTK_MODS_DIR", root);
    cfg_set("TOTK_MODS_ORDER", "A|B|C");
    cfg_set("TOTK_MODS_DISABLED", "");
    cfg_set("TOTK_MODS_MERGE", "auto");
    mods_rescan();
    mods_scan();
    uint32_t key = 0;
    check(mods_merge_pending(&key) == 0, "folder mods sharing only audio, textures and the size table: no merge");
    put(root, "A/romfs/RSDB/ActorInfo.Product.121.rstbl.byml.zs");
    put(root, "C/romfs/RSDB/ActorInfo.Product.121.rstbl.byml.zs");
    mods_rescan();
    mods_scan();
    uint32_t k1 = 0;
    check(mods_merge_pending(&k1) == 2, "two folder mods sharing a data table ask for the merge");
    cfg_set("TOTK_MODS_ORDER", "C|A|B");
    mods_rescan();
    mods_scan();
    uint32_t k2 = 0;
    check(mods_merge_pending(&k2) == 2 && k2 != k1, "another order asks for another merge");
    cfg_set("TOTK_MODS_DISABLED", "C");
    mods_rescan();
    mods_scan();
    key = 0;
    check(mods_merge_pending(&key) == 0, "the other mod switched off: no merge");
    // The game's text is a layer under the mods (mods_merge.c folder_needs_text_base): one folder mod whose messages miss the
    // game's language (English only here, as the ZGW converter's mods\ZGW) asks for the merge that puts them on the
    // game's archive for that language; one that ships the language's own archive replaces it whole and does not.
    {
        cfg_set("TOTK_MODS_DISABLED", "B|C");
        put(root, "A/romfs/Mals/USen.Product.121.sarc.zs");
        const char *lang = cfg_get("TOTK_LANG");
        char was[32];
        snprintf(was, sizeof was, "%s", lang ? lang : "");
        static const struct { const char *lang; int want; const char *what; } cases[] = {
            {"en-US", 0, "English-only messages in US English: no merge"},
            {"", 0, "English-only messages with no language set (US English): no merge"},
            {"es", 1, "English-only messages in Spanish ask for the merge onto EUes"},
            {"es-419", 1, "English-only messages in Latin American Spanish ask for the merge onto USes"},
            {"en-GB", 1, "English-only messages in British English ask for the merge onto EUen"},
            {"ja", 1, "English-only messages in Japanese ask for the merge onto JPja"},
        };
        for (size_t i = 0; i < sizeof cases / sizeof *cases; i++) {
            cfg_set("TOTK_LANG", cases[i].lang);
            mods_rescan();
            mods_scan();
            key = 0;
            check(mods_merge_pending(&key) == cases[i].want, cases[i].what);
        }
        uint32_t k_es = 0, k_ja = 0;
        cfg_set("TOTK_LANG", "es");
        mods_rescan();
        mods_scan();
        mods_merge_pending(&k_es);
        cfg_set("TOTK_LANG", "ja");
        mods_rescan();
        mods_scan();
        mods_merge_pending(&k_ja);
        check(k_es != k_ja, "another language asks for another merge");
        cfg_set("TOTK_LANG", "es");
        put(root, "A/romfs/Mals/EUes.Product.121.sarc.zs");
        mods_rescan();
        mods_scan();
        key = 0;
        check(mods_merge_pending(&key) == 0, "a folder mod with its own Spanish archive in Spanish: no merge");
        char p[2048];
        snprintf(p, sizeof p, "%s/A/romfs/Mals/EUes.Product.121.sarc.zs", root);
        plat_fs_unlink(p);
        snprintf(p, sizeof p, "%s/A/romfs/Mals/USen.Product.121.sarc.zs", root);
        plat_fs_unlink(p);
        cfg_set("TOTK_LANG", was);
        cfg_set("TOTK_MODS_DISABLED", "C");
    }
    // The imported Portuguese text is a layer under the mods (mods_merge.c folder_merge_conflicts): with Portuguese chosen on
    // a build before 1.4.3, one folder mod with messages of its own (English only here) asks for the merge that puts
    // them on the Portuguese text; in another language it does not. Skipped when the folder has an import of its own.
    strcpy(cut + 1, "romfs-pt-br/Mals/EUen.Product.121.sarc.zs");
    if (!RT_V143 && !plat_file_exists(stamp)) {
        cfg_set("TOTK_MODS_DISABLED", "B|C");
        put(root, "A/romfs/Mals/USen.Product.121.sarc.zs");
        const char *lang = cfg_get("TOTK_LANG");
        char was[32];
        snprintf(was, sizeof was, "%s", lang ? lang : "");
        cfg_set("TOTK_LANG", "en-US");
        mods_rescan();
        mods_scan();
        key = 0;
        check(mods_merge_pending(&key) == 0, "one folder mod with messages, no Portuguese import: no merge");
        char dir[1100];
        snprintf(dir, sizeof dir, "%s", stamp);
        *strrchr(dir, '/') = 0;
        plat_file_mkdir_p(dir);
        plat_file_write(stamp, "probe", 5);
        mods_rescan();
        mods_scan();
        key = 0;
        check(mods_merge_pending(&key) == 0, "the Portuguese import in English: no merge");
        cfg_set("TOTK_LANG", "pt-BR");
        mods_rescan();
        mods_scan();
        key = 0;
        check(mods_merge_pending(&key) == 1, "one folder mod's messages on the Portuguese import ask for the merge");
        cfg_set("TOTK_LANG", was);
        plat_fs_unlink(stamp);
        plat_fs_rmdir(dir);
        *strrchr(dir, '/') = 0;
        plat_fs_rmdir(dir);
    }
    cfg_set("TOTK_MODS_DISABLED", "");
    cfg_set("TOTK_MODS_ORDER", "");
    cfg_set("TOTK_MODS_MERGE", "");
    mods_rescan();
    remove_tree(root);
}

// plugins_heap_known() relies on plugin_writes_heapdef() so an unrelated second plugin (e.g. Zonai Fieldworks)
// does not clamp TextureHeap growth or re-enable the 3008 MiB pool cap when ZGW is held at mode 0.
static void probe_plugin_heap(void) {
    static const PluginWrite writes[] = {
        {0, "main", 0xe7e3c0, 0xaa1303e0u, 0x153e3316u, 0},   // plugin 0: ZGW 1.2.1 HeapDef hook
        {1, "main", 0x100000, 0xd503201fu, 0x14000001u, 0},   // plugin 1: unrelated plugin (e.g. Zonai Fieldworks)
        {1, "sdk",  0xe7e3c0, 0xd503201fu, 0x14000001u, 0},   // plugin 1: same offset in sdk, not main
        {2, "main", 0xe7e3c0, 0xaa1303e0u, 0x153e3316u, 0},   // plugin 2: unrecognised 1.2.1 HeapDef hooker
        {3, "main", 0xbe0b9c, 0xaa1303e0u, 0x153e3316u, 0},   // plugin 3: unrecognised 1.4.3 HeapDef hooker
        {4, "main", 0xebc680, 0xaa1303e0u, 0x153e3316u, 0},   // plugin 4: unrecognised 1.1.0 HeapDef hooker
    };
    const int n = (int)(sizeof writes / sizeof *writes);
    check(plugin_writes_heapdef(writes, n, 0, 121) == 1, "ZGW 1.2.1 HeapDef hook detected");
    check(plugin_writes_heapdef(writes, n, 1, 121) == 0, "unrelated plugin on 1.2.1 does not touch HeapDef");
    check(plugin_writes_heapdef(writes, n, 1, 143) == 0, "unrelated plugin on 1.4.3 does not touch HeapDef");
    check(plugin_writes_heapdef(writes, n, 2, 121) == 1, "unrecognised 1.2.1 HeapDef hooker detected");
    check(plugin_writes_heapdef(writes, n, 2, 143) == 0, "1.2.1 HeapDef offset does not trigger on 1.4.3");
    check(plugin_writes_heapdef(writes, n, 3, 143) == 1, "unrecognised 1.4.3 HeapDef hooker detected");
    check(plugin_writes_heapdef(writes, n, 4, 110) == 1, "unrecognised 1.1.0 HeapDef hooker detected");
    check(plugin_writes_heapdef(writes, n, 1, 999) == 1, "unknown game version stays conservative");
}

// Several mod patches of one mod (mods_patches.c): their order, their defaults and switches, and a stale one that
// keeps its switch. The patch folders lie in mod-patches/ next to totk.exe, as the setup's do, and are removed again.
static void probe_patches(const char *root) {
#define PROBE_SHA "ba9c736f19e7f60b7f6764adb0b7908c0a2b394e09b6c09863528c7f2bc86095"
    static const struct { const char *id, *text; } made[] = {
        {"probe-a", "target=P\nlabel=A\nsource=x.bin\t5\t" PROBE_SHA "\n"},
        {"probe-b", "target=P\nlabel=B\ndesc=What B does\ndefault=off\nsource=x.bin\t5\t" PROBE_SHA "\n"},
        {"probe-c", "target=P\norder=-1\nsource=x.bin\t5\t" PROBE_SHA "\n"},
        {"probe-d", "target=P\ndefault=off\nsource=x.bin\t6\t" PROBE_SHA "\n"},   // x.bin has another size: stale
    };
    enum { NMADE = sizeof made / sizeof *made };
    char base[1100], path[1400];
    snprintf(base, sizeof base, "%.*smod-patches", (int)(strlen(root) - strlen("mods-probe")), root);
    int had = plat_dir_exists(base);
    for (int i = 0; i < NMADE; i++) {
        snprintf(path, sizeof path, "%s/romfs/x.bin", made[i].id);
        put(base, path);
        snprintf(path, sizeof path, "%s/%s/patch.txt", base, made[i].id);
        plat_file_write(path, made[i].text, strlen(made[i].text));
    }
    remove_tree(root);
    put(root, "P/romfs/x.bin");
    mods_probe_cache("", "");
    cfg_set("TOTK_MODS_DIR", root);
    cfg_set("TOTK_MODS_ORDER", "");
    cfg_set("TOTK_MODS_DISABLED", "");
    cfg_set("TOTK_MOD_PATCHES_OFF", "");
    cfg_set("TOTK_MOD_PATCHES_ON", "probe-d");
    mods_rescan();
    mods_scan();
    ModInfo *m = by_name("P");
    check(m && m->patch_count == NMADE, "four patches of one mod");
    if (m && m->patch_count == NMADE) {
        const ModPatch *p = m->patches;
        check(same(p[0].id, "probe-c") && same(p[1].id, "probe-a") && same(p[2].id, "probe-b") && same(p[3].id, "probe-d"),
              "patches go by order=, then by folder name");
        check(same(p[0].label, "probe-c") && same(p[1].label, "A") && same(p[2].desc, "What B does") && !p[1].desc[0],
              "a patch's label and description");
        check(p[0].state == MOD_PATCH_ON && p[1].state == MOD_PATCH_ON, "a patch is on by default");
        check(p[2].state == MOD_PATCH_OFF, "default=off: off until it is switched on");
        check(p[3].state == MOD_PATCH_STALE, "a patch made from another file is stale");
        snprintf(path, sizeof path, "%s/probe-b", base);
        check(!mods_patch_maps_used(path), "the material maps of a patch that is off by default stay out");
        check(!mods_changed(), "patches: nothing changed after the scan");
        mods_set_patch(0, 2, 1);
        check(p[2].state == MOD_PATCH_ON && mods_changed(), "one patch switched on");
        check(mods_patch_maps_used(path), "and its material maps with it");
        check(same(cfg_get("TOTK_MOD_PATCHES_ON"), "probe-b|probe-d"), "mod_patches_on keeps a stale patch's switch");
        mods_set_patch(0, 1, 0);
        check(same(cfg_get("TOTK_MOD_PATCHES_OFF"), "probe-a") && p[0].state == MOD_PATCH_ON, "only that patch goes off");
        mods_set_patch(0, 3, 1);
        check(p[3].state == MOD_PATCH_STALE, "a stale patch stays off");
        mods_rescan();
        mods_scan();
        m = by_name("P");
        check(m && m->patch_count == NMADE && m->patches[1].state == MOD_PATCH_OFF && m->patches[2].state == MOD_PATCH_ON,
              "the switches hold at the next start");
    }
    // The port's own code patches for ZGW (the higher id is the later one): listed by the mod's files, whatever its name, never a restart
    if (rt_patch_set("zgw_wheel") >= 0 && rt_patch_set("anim_player") >= 0 && rt_patch_set("armor_sets") >= 0) {
        enum { NCODE = 6 };
        put(root, "Merged/romfs/PoseWheel/zgw-pose-wheel.json");
        put(root, "Files/romfs/PoseWheel/zgw-pose-wheel.json");
        put(root, "Merged/exefs/subsdk2");
        cfg_set("TOTK_MOD_PATCHES_ON", "");
        mods_rescan();
        mods_scan();
        const ModInfo *z = by_name("Merged"), *files = by_name("Files");
        check(z && z->patch_count == NCODE && same(z->patches[0].id, "zgw-auto-gear") && same(z->patches[NCODE - 1].id, "zgw-pose-wheel") &&
                  z->patches[0].state == MOD_PATCH_OFF && z->patches[NCODE - 1].state == MOD_PATCH_OFF,
              "the code patches: under a mod with ZGW's pose menu, off by default");
        check(files && !files->patch_count, "not under one without its plugin");
        for (int i = 0; z && z->patch_count == NCODE && i < mods_count(); i++)
            if (mods_at(i) == z) mods_set_patch(i, NCODE - 1, 1);
        check(z && z->patch_count == NCODE && z->patches[NCODE - 1].state == MOD_PATCH_ON && z->patches[0].state == MOD_PATCH_OFF && !mods_changed(),
              "one switches without the other and without a restart");
        check(same(cfg_get("TOTK_MOD_PATCHES_ON"), "zgw-pose-wheel"), "mod_patches_on names it");
        // ZGW merged into one mod and switched off on its own: one set of switches in the menu, under the one that is on
        put(root, "Alone/romfs/PoseWheel/zgw-pose-wheel.json");
        put(root, "Alone/exefs/subsdk2");
        cfg_set("TOTK_MODS_ORDER", "Alone|Merged");
        cfg_set("TOTK_MODS_DISABLED", "Alone");
        mods_rescan();
        mods_scan();
        const ModInfo *alone = by_name("Alone"), *merged = by_name("Merged");
        check(alone && merged && alone->patch_count == NCODE && merged->patch_count == NCODE && mods_at(0) == alone,
              "two mods with ZGW, the one that is off first");
        check(merged && mods_at(mods_code_patch_row()) == merged, "the switches stand under the mod that is switched on");
        for (int i = 0; i < mods_count(); i++) mods_set_enabled(i, 0);
        check(mods_code_patch_row() == 0, "under the first of them while none is used");
        cfg_set("TOTK_MODS_ORDER", "");
        cfg_set("TOTK_MODS_DISABLED", "");
    }
    for (int i = 0; i < NMADE; i++) {
        snprintf(path, sizeof path, "%s/%s", base, made[i].id);
        remove_tree(path);
    }
    if (!had) plat_fs_rmdir(base);
    cfg_set("TOTK_MOD_PATCHES_OFF", "");
    cfg_set("TOTK_MOD_PATCHES_ON", "");
#undef PROBE_SHA
}

int probe_mods(void) {
    char root[1024];
    if (!plat_exe_path(root, sizeof root)) return 1;
    size_t n = strlen(root);
    while (n && root[n - 1] != '/' && root[n - 1] != '\\') n--;
    if (!n || n + sizeof "mods-probe" > sizeof root) return 1;
    strcpy(root + n, "mods-probe");
    static const struct { const char *name; int zgw; } names[] = {
        {"ZGW", 1}, {"zgw", 1}, {"ZGW 1.0.8", 1}, {"ZGW-1.0.8.tkcl", 1}, {"ZGWX", 0}, {"ZG", 0}, {"", 0}, {"My ZGW addon", 0},
    };
    for (size_t i = 0; i < sizeof names / sizeof *names; i++)
        check(mods_zgw_name(names[i].name) == names[i].zgw, "a folder or archive named as ZGW");
    static void (*const scenes[])(const char *) = {probe_list, probe_texture_packs, probe_data, probe_code, probe_plugins,
                                                   probe_folder_merge, probe_patches};
    for (size_t i = 0; i < sizeof scenes / sizeof *scenes; i++) {
        remove_tree(root);
        plat_file_mkdir_p(root);
        mods_probe_cache("", "");         // not the lists of the build beside this exe
        mods_probe_plugins("", "");
        cfg_set("TOTK_MODS_WITHOUT_CODE", "0");
        scenes[i](root);
        remove_tree(root);
        scan(root, "", "", "");
    }
    mods_probe_cache(NULL, NULL);
    mods_probe_plugins(NULL, NULL);
    cfg_set("TOTK_MODS_WITHOUT_CODE", "");
    probe_plugin_heap();
    printf("mods: %s\n", failures ? "FAIL" : "ok");
    return layout_probe() || failures;
}
