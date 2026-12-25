// --probe-mods: the mods folder scan, its order and switches (mods.c). Builds a mods folder of its own next to totk.exe,
// scans it and removes it. Also the resource size table's entries of the members of the mods' packs (restbl_probe.c).
// Needs no game files.
#include <stdio.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "mods.h"
#include "texpacks.h"
#include "platform/platform.h"
#include "plugin_writes.h"
#include "restbl.h"

static int fails;
#define CHECK(c, what) do { if (!(c)) { fails++; fprintf(stderr, "FAIL mods: %s\n", what); } } while (0)
#define EQ(a, b) ((a) && !strcmp((a), (b)))

// root/rel as a file of a few bytes (rel ends in '/': a folder), with every folder above it.
static void put(const char *root, const char *rel) {
    char p[2048];
    snprintf(p, sizeof p, "%s/%s", root, rel);
    char *slash = strrchr(p, '/');
    *slash = 0;
    plat_file_mkdir_p(p);
    *slash = '/';
    if (slash[1]) plat_file_write(p, "probe", 5);
}

static int remove_cb(const char *name, int kind, uint64_t size, void *ctx);
static void remove_tree(const char *dir) {
    plat_fs_list(dir, remove_cb, (void *)dir);
    plat_fs_rmdir(dir);
}
static int remove_cb(const char *name, int kind, uint64_t size, void *ctx) {
    (void)size;
    char sub[2048];
    snprintf(sub, sizeof sub, "%s/%s", (const char *)ctx, name);
    if (kind == PLAT_FS_DIR) remove_tree(sub);
    else plat_fs_unlink(sub);
    return 1;
}

static uint32_t fnv(const char *p, size_t n) {
    uint32_t h = 0x811C9DC5u;
    for (size_t i = 0; i < n; i++) h = (h ^ (uint8_t)p[i]) * 0x01000193u;
    return h;
}

static ModInfo *by_name(const char *name) {
    for (int i = 0; mods_at(i); i++)
        if (!strcmp(mods_at(i)->name, name)) return mods_at(i);
    return NULL;
}

// mods_exefs_data's store into a buffer standing in for main
static int store_buffer(uint64_t a, const uint8_t *p, int n) {
    memcpy((void *)(uintptr_t)a, p, (size_t)n);
    return 1;
}

// A second scan of a folder of its own: data writes of ExeFS patch files (build-cache/exefs.data, given as text).
static void probe_data(const char *root) {
    remove_tree(root);
    plat_file_mkdir_p(root);
    const char *bid = *mods_main_build_id() ? mods_main_build_id() : "0";
    char n_ips[160], p_ips[160], q_ips[160], x_ips[160], y_ips[160], w_ips[160], z_ips[160];
    snprintf(n_ips, sizeof n_ips, "N/exefs/%s.ips", bid);
    snprintf(p_ips, sizeof p_ips, "P/exefs/%s.ips", bid);
    snprintf(q_ips, sizeof q_ips, "Q/exefs/%s.ips", bid);
    snprintf(x_ips, sizeof x_ips, "X/exefs/%s.ips", bid);
    snprintf(y_ips, sizeof y_ips, "Y/exefs/%s.ips", bid);
    snprintf(w_ips, sizeof w_ips, "W/exefs/%s.ips", bid);
    snprintf(z_ips, sizeof z_ips, "Z/exefs/%s.ips", bid);
    const char *files[] = {n_ips, p_ips, q_ips, x_ips, y_ips, w_ips, z_ips};
    for (size_t i = 0; i < sizeof files / sizeof *files; i++) put(root, files[i]);
    uint32_t kn = fnv(n_ips, strlen(n_ips)), kp = fnv(p_ips, strlen(p_ips)), kq = fnv(q_ips, strlen(q_ips));
    uint32_t kx = fnv(x_ips, strlen(x_ips)), ky = fnv(y_ips, strlen(y_ips)), kw = fnv(w_ips, strlen(w_ips));
    uint32_t kz = fnv(z_ips, strlen(z_ips));
    uint32_t c = fnv("probe", 5);
    char status[1024], data[1024];
    snprintf(status, sizeof status,
             "%08X\t%08X\tdata\t-\tdata 11\n%08X\t%08X\tdata\t-\tdata 1\n%08X\t%08X\tdata\t-\tdata 4\n"
             "%08X\t%08X\tdata\t-\tdata 1\n%08X\t%08X\tdata\t-\tdata 1\n"
             "%08X\t%08X\tdata\t-\tdata 4\n%08X\t%08X\tdata\t-\tdata 4\n",
             kn, c, kp, c, kq, c, kx, c, ky, c, kw, c, kz, c);
    snprintf(data, sizeof data,
             "# file hash, content hash, offset in main, bytes[, base]\n"
             "%08X\t%08X\t10\t414243\n"                   // N: three bytes of data
             "%08X\t%08X\t18\t0800000000000000\tbase\r\n"  // N: a DT_RELR word, 8 plus main's base (a CRLF line)
             "DEADBEEF\t%08X\t20\t99\n"                   // another file's: not N's
             "%08X\t%08X\t4\t77\n"                         // P: below main's data
             "%08X\t%08X\t30\t66\n"                        // Q: 1 of the 4 bytes its status counts
             "%08X\t%08X\t28\tBB\n"                        // X: the byte Y writes too
             "%08X\t%08X\t28\tAA\n"                        // Y, above X in the order: its byte stays
             "%08X\t%08X\t0\t11223344\ttext\n"              // W: new code in a zero gap below main's data
             "%08X\t%08X\t4\tC0035FD6\ttext\n",             // Z: the same, beside W's
             kn, c, kn, c, c, kp, c, kq, c, kx, c, ky, c, kw, c, kz, c);
    mods_probe_cache(status, data);
    cfg_set("TOTK_MODS_DIR", root);
    cfg_set("TOTK_MODS_ORDER", "Y");   // Y on top, the rest by name: Y N P Q W X Z
    cfg_set("TOTK_MODS_DISABLED", "");
    mods_rescan();
    mods_scan();
    ModInfo *n = by_name("N"), *p = by_name("P"), *q = by_name("Q");
    ModInfo *w = by_name("W"), *z = by_name("Z");
    CHECK(n && p && q && by_name("X") && by_name("Y") && w && z, "second scan: seven mods");
    if (n && p && q && w && z) {
        CHECK(n->kind == MOD_EXEFS && n->problem == MOD_OK && n->ndata == 1 && !n->nsets,
              "an ExeFS patch file with data writes only makes a usable mod");
        uint8_t img[0x40];
        memset(img, 0, sizeof img);
        uint64_t base = (uint64_t)(uintptr_t)img, word;
        long stored = mods_exefs_data(n, base, sizeof img, 8, store_buffer);
        memcpy(&word, img + 0x18, 8);
        CHECK(stored == 11 && !memcmp(img + 0x10, "ABC", 3) && word == base + 8 && !img[0x20],
              "data writes: bytes as they are, a DT_RELR word rebased, other files' lines left");
        memset(img, 0x5A, sizeof img);
        int untouched = 1;
        CHECK(mods_exefs_data(p, base, sizeof img, 8, store_buffer) == -1, "a line below main's data keeps all out");
        CHECK(n->data_bytes == 11 && q->data_bytes == 4, "the status lines count the data bytes");
        CHECK(mods_exefs_data(q, base, sizeof img, 8, store_buffer) == -1,
              "a data file holding fewer bytes than the status counts keeps all out");
        for (size_t i = 0; i < sizeof img; i++) untouched &= img[i] == 0x5A;
        CHECK(untouched, "nothing stored when a line does not fit or bytes are missing");
        // text lines (tools/exefs_patches.py far_convert's code caves) lie below main's data, but only over zero
        // bytes: anything else there is the game's code
        memset(img, 0, sizeof img);
        CHECK(mods_exefs_data(z, base, sizeof img, 8, store_buffer) == 4 && !memcmp(img + 4, "\xC0\x03\x5F\xD6", 4),
              "a text line is stored below main's data, over zero bytes");
        memset(img, 0, sizeof img);
        img[3] = 0x14;
        CHECK(mods_exefs_data(w, base, sizeof img, 8, store_buffer) == -1 && !img[0] && img[3] == 0x14,
              "a text line over bytes that are not zero keeps all out");
        CHECK(mods_exefs_data(w, base, sizeof img, 8, NULL) == -1 && !img[0] && img[3] == 0x14,
              "the direct store checks every text byte before writing");
        memset(img, 0, sizeof img);
        CHECK(mods_exefs_data(z, base, sizeof img, 8, NULL) == 4 && !memcmp(img + 4, "\xC0\x03\x5F\xD6", 4),
              "the direct store accepts a zero text gap");
        CHECK(mods_exefs_data(z, base, sizeof img, 8, NULL) == -1,
              "reusing a region never skips the zero check on a later patch");
        // every enabled mod as at start: X and Y write the same byte, and Y, the higher one, wins as its RomFS files
        // would; P and Q stay out as above
        memset(img, 0, sizeof img);
        CHECK(EQ(mods_at(0)->name, "Y") && EQ(mods_at(5)->name, "X") && EQ(mods_at(6)->name, "Z"),
              "mods_order puts Y on top and the rest by name below it");
        mods_exefs_apply(base, sizeof img, 8, store_buffer);
        CHECK(img[0x28] == 0xAA, "two mods write the same byte: the top mod's byte stays");
        CHECK(!memcmp(img + 0x10, "ABC", 3) && !img[0x30], "the other mods' data as each one stores it alone");
        const ModInfo *xm = by_name("X"), *ym = by_name("Y");
        CHECK(mods_conflict_count() == 1 && xm && ym && mods_conflict_at(0)->winner == ym->id &&
                  mods_conflict_at(0)->loser == xm->id && mods_conflict_at(0)->part == MOD_PART_DATA &&
                  mods_conflict_at(0)->count == 1,
              "the conflict table: Y overrides X at one byte of data");
    }
    mods_probe_cache(NULL, NULL);
    remove_tree(root);
}

// "mod_<key>": the name tools/exefs_patches.py gives the patch set of the file at rel (mod folder name / path in it).
static void set_name(char *out, size_t cap, const char *rel) { snprintf(out, cap, "mod_%08x", fnv(rel, strlen(rel))); }

// Code sites several mods patch (patches.c rt_patch_picks): a set table of the probe's own, with the sets of the ExeFS
// patch files of A (one file), B (two files) and C (one, switched off) and three contested sites:
//   0: A and B's first file    the higher mod's set runs; a conflict of B over A or A over B
//   1: B's two files           the later file in the mod runs; no conflict
//   2: C and A                 C is off, so A's runs; no conflict
static void probe_code(const char *root) {
    remove_tree(root);
    plat_file_mkdir_p(root);
    const char *bid = *mods_main_build_id() ? mods_main_build_id() : "0";
    char a[160], b1[160], b2[160], c[160];
    snprintf(a, sizeof a, "A/exefs/%s.ips", bid);
    snprintf(b1, sizeof b1, "B/atmosphere/exefs_patches/one/%s.ips", bid);
    snprintf(b2, sizeof b2, "B/atmosphere/exefs_patches/two/%s.ips", bid);
    snprintf(c, sizeof c, "C/exefs/%s.ips", bid);
    const char *files[] = {a, b1, b2, c};
    static char names[5][16];
    static const char *const table[] = {"fps60", names[1], names[2], names[3], names[4]};
    char status[512] = "";
    for (int i = 0; i < 4; i++) {
        put(root, files[i]);
        set_name(names[i + 1], sizeof names[i + 1], files[i]);
        size_t at = strlen(status);
        snprintf(status + at, sizeof status - at, "%08X\t%08X\tcode\t-\t\n", fnv(files[i], strlen(files[i])),
                 fnv("probe", 5));
    }
    static const int16_t s0[] = {1, 2}, s1[] = {2, 3}, s2[] = {4, 1};
    static const RtPatchPick picks[] = {{"main", 0x100, s0, 2}, {"main", 0x200, s1, 2}, {"main", 0x300, s2, 2}};
    mods_probe_cache(status, "");
    cfg_set("TOTK_MODS_DIR", root);
    cfg_set("TOTK_MODS_DISABLED", "C");
    for (int round = 0; round < 2; round++) {
        cfg_set("TOTK_MODS_ORDER", round ? "A|B" : "B|A");
        mods_rescan();
        mods_scan();
        rt_patch_probe_table(table, 5, picks, 3);
        mods_exefs_apply(0, 0, 0, NULL);
        const ModInfo *am = by_name("A"), *bm = by_name("B");
        CHECK(am && bm && am->nsets == 1 && bm->nsets == 2 && am->problem == MOD_OK, "code scan: A one set, B two");
        if (!am || !bm) break;
        const ModInfo *hi = round ? am : bm, *lo = round ? bm : am;
        CHECK(rt_patch_pick_winner(0) == (round ? 0 : 1), round ? "A above B: A's code runs at their site"
                                                                : "B above A: B's code runs at their site");
        CHECK(rt_patch_pick_winner(1) == 1, "two files of one mod on a site: the later file's code runs");
        CHECK(rt_patch_pick_winner(2) == 1 && !rt_patch_enabled(4), "a switched-off mod's set stays off");
        CHECK(mods_conflict_count() == 1 && mods_conflict_at(0)->winner == hi->id &&
                  mods_conflict_at(0)->loser == lo->id && mods_conflict_at(0)->part == MOD_PART_CODE &&
                  mods_conflict_at(0)->count == 1,
              "the conflict table: the higher mod overrides the lower one at one code site, and only there");
        // the winner switched off at run time: the site takes the other mod's set
        rt_patch_switch(round ? 1 : 2, 0);
        CHECK(rt_patch_pick_winner(0) == (round ? 1 : 0), "a contested site follows a switch of its winner");
    }
    // the table itself: one entry per pair and part, counts adding up
    mods_conflict(7, 8, MOD_PART_FILES, 2);
    mods_conflict(7, 8, MOD_PART_FILES, 3);
    const ModConflict *last = mods_conflict_at(mods_conflict_count() - 1);
    CHECK(last && last->winner == 7 && last->count == 5, "mods_conflict adds to the pair's entry");
    rt_patch_probe_table(NULL, 0, NULL, 0);
    cfg_set("TOTK_MODS_DISABLED", "");
    mods_probe_cache(NULL, NULL);
    remove_tree(root);
}

// build-cache/plugins.status lines (tools/exefs_plugins.py) that refuse the probe's subsdk9 files of E and H: they stay
// code the port cannot run.
static const char *refused_plugins(void) {
    static char text[256];
    snprintf(text, sizeof text, "%08X\t%08X\tunsupported\t-\tthe init called svc 0x40\n"
             "%08X\t%08X\tunsupported\t-\tthe init called svc 0x40\n", fnv("E/exefs/subsdk9", 15), fnv("probe", 5),
             fnv("H/exefs/subsdk9", 15), fnv("probe", 5));
    return text;
}

// Mod plugins (build-cache/plugins.status, plugins.stale; mods.c plugin_file, mods_plugin_off) in a folder of their own:
//   P  RomFS + a built plugin (7 hooks)       its set on, ranked by the order; a contested site with Q's patch file
//   Q  an ExeFS patch file on P's site
//   R  a plugin the build has no line for     waits for the rebuild
//   S  RomFS + a refused plugin               off, the reason kept; used without its code, the rest runs
//   T  a built plugin + a refused one         each judged alone: off for the refused one, its reason kept; used
//                                             without its code, the built one's set runs
// Then P's start differs from the build (mods_plugin_off): its set goes off, Q's code runs at the site, the conflict
// goes, a stale line marks P's file, and the next scan has P wait for the rebuild.
static void probe_plugins(const char *root) {
    remove_tree(root);
    plat_file_mkdir_p(root);
    const char *bid = *mods_main_build_id() ? mods_main_build_id() : "0";
    char q[160];
    snprintf(q, sizeof q, "Q/exefs/%s.ips", bid);
    static const char *const files[] = {"P/romfs/p.bin", "P/exefs/subsdk9", "R/exefs/subsdk9", "S/romfs/s.bin",
                                        "S/exefs/subsdk9", "T/exefs/subsdk8", "T/exefs/subsdk9"};
    for (size_t i = 0; i < sizeof files / sizeof *files; i++) put(root, files[i]);
    put(root, q);
    static char names[4][16];
    static const char *const table[] = {"fps60", names[1], names[2], names[3]};
    set_name(names[1], sizeof names[1], "P/exefs/subsdk9");
    set_name(names[2], sizeof names[2], q);
    set_name(names[3], sizeof names[3], "T/exefs/subsdk9");
    char status[256], plugins[512];
    snprintf(status, sizeof status, "%08X\t%08X\tcode\t-\t\n", fnv(q, strlen(q)), fnv("probe", 5));
    snprintf(plugins, sizeof plugins, "%08X\t%08X\tplugin\tfps60\tplugin0, 7 hooks\n"
             "%08X\t%08X\tunsupported\t-\tthe code its hooks reach has svc 0x40\n"
             "%08X\t%08X\tplugin\t-\tplugin1, 2 hooks\n"
             "%08X\t%08X\tunsupported\t-\tthe run was refused: svc 0x1 at plugin2+0x50a0\n", fnv("P/exefs/subsdk9", 15),
             fnv("probe", 5), fnv("S/exefs/subsdk9", 15), fnv("probe", 5), fnv("T/exefs/subsdk9", 15), fnv("probe", 5),
             fnv("T/exefs/subsdk8", 15), fnv("probe", 5));
    static const int16_t s0[] = {1, 2};
    static const RtPatchPick picks[] = {{"main", 0x100, s0, 2}};
    mods_probe_cache(status, "");
    mods_probe_plugins(plugins, "");
    cfg_set("TOTK_MODS_DIR", root);
    cfg_set("TOTK_MODS_DISABLED", "");
    cfg_set("TOTK_MODS_NO_CODE", "");
    for (int round = 0; round < 2; round++) {
        cfg_set("TOTK_MODS_ORDER", round ? "Q|P" : "P|Q");
        mods_rescan();
        mods_scan();
        rt_patch_probe_table(table, 4, picks, 1);
        rt_patch_switch(0, 1);
        mods_exefs_apply(0, 0, 0, NULL);
        const ModInfo *pm = by_name("P"), *qm = by_name("Q"), *rm = by_name("R"), *sm = by_name("S"),
                      *tm = by_name("T");
        CHECK(pm && qm && rm && sm && tm, "plugin scan: five mods");
        if (!pm || !qm || !rm || !sm || !tm) break;
        CHECK(pm->problem == MOD_OK && pm->nsets == 1 && pm->nplugins == 1 && pm->plugin_hooks == 7 && !pm->code[0] &&
                  EQ(pm->overrides, "fps60"), "a built plugin: its set, its hooks, the built-in set it replaces");
        CHECK(rt_patch_enabled(1) && !rt_patch_enabled(0), "the plugin's set on, the built-in set it replaces off");
        CHECK(rt_patch_pick_winner(0) == (round ? 1 : 0), round ? "Q above P: Q's patch runs at their site"
                                                                : "P above Q: P's plugin hook runs at their site");
        CHECK(mods_conflict_count() == 1 && mods_conflict_at(0)->part == MOD_PART_CODE &&
                  mods_conflict_at(0)->winner == (round ? qm : pm)->id,
              "the conflict table: a plugin site against a patch file goes by the order");
        CHECK(rm->problem == MOD_EXEFS_LATER && rm->pending == 1, "a plugin the build lacks waits for the rebuild");
        CHECK(sm->problem == MOD_PLUGIN && EQ(sm->code, "subsdk9") && strstr(sm->plugin_note, "svc 0x40"),
              "a refused plugin keeps its mod off and says why");
        CHECK(tm->problem == MOD_PLUGIN && tm->nplugins == 1 && tm->plugin_hooks == 2 && EQ(tm->code, "subsdk8") &&
                  strstr(tm->plugin_note, "svc 0x1") && !rt_patch_enabled(3),
              "a built plugin beside a refused one: the mod off, the refused one's reason on its row");
    }
    // P above Q, then P's start differs from the build
    cfg_set("TOTK_MODS_ORDER", "P|Q");
    mods_rescan();
    mods_scan();
    rt_patch_probe_table(table, 4, picks, 1);
    mods_exefs_apply(0, 0, 0, NULL);
    mods_plugin_off(1, "probe: 1 of the words the build recorded were not written");
    const ModInfo *pm = by_name("P");
    CHECK(!rt_patch_enabled(1) && rt_patch_pick_winner(0) == 1, "a plugin off at start: the other mod's patch runs");
    CHECK(pm && strstr(pm->plugin_off, "were not written"), "its row says why");
    CHECK(mods_conflict_count() == 0, "its conflict goes with it");
    cfg_set("TOTK_MODS_NO_CODE", "S|T");
    mods_rescan();
    mods_scan();
    rt_patch_probe_table(table, 4, picks, 1);
    mods_exefs_apply(0, 0, 0, NULL);
    pm = by_name("P");
    const ModInfo *sm = by_name("S"), *tm = by_name("T");
    CHECK(pm && pm->problem == MOD_EXEFS_LATER && pm->pending == 1, "the next start: its file waits for the rebuild");
    CHECK(sm && sm->problem == MOD_OK && sm->plugin_note[0], "a refused plugin used without its code: the rest runs");
    CHECK(tm && tm->problem == MOD_OK && tm->plugin_note[0] && rt_patch_enabled(3),
          "a built plugin beside a refused one, used without its code: the built one's set runs");
    rt_patch_probe_table(NULL, 0, NULL, 0);
    cfg_set("TOTK_MODS_NO_CODE", "");
    cfg_set("TOTK_MODS_ORDER", "");
    mods_probe_cache(NULL, NULL);
    mods_probe_plugins(refused_plugins(), "");
    remove_tree(root);
}

// Mods with code the port cannot run (a code module, an ExeFS patch file it cannot apply): used without that code
// by their own switch (mods_no_code) or by mods_without_code for every mod.
static void probe_without_code(const char *root) {
    remove_tree(root);
    plat_file_mkdir_p(root);
    const char *bid = *mods_main_build_id() ? mods_main_build_id() : "0";
    char u[160], v[160];
    snprintf(u, sizeof u, "U/exefs/%s.ips", bid);   // with RomFS files: the rest is usable
    snprintf(v, sizeof v, "V/exefs/%s.ips", bid);   // nothing else
    static const char *const files[] = {"E/exefs/subsdk9", "H/romfs/h.bin", "H/exefs/subsdk9", "I/romfs/i.bin",
                                        "I/exefs/main", "U/romfs/u.bin"};
    for (size_t i = 0; i < sizeof files / sizeof *files; i++) put(root, files[i]);
    put(root, u);
    put(root, v);
    char status[256];
    snprintf(status, sizeof status, "%08X\t%08X\tunsupported\t-\tit writes outside main\n"
             "%08X\t%08X\tunsupported\t-\tit writes outside main\n", fnv(u, strlen(u)), fnv("probe", 5),
             fnv(v, strlen(v)), fnv("probe", 5));
    mods_probe_cache(status, "");
    cfg_set("TOTK_MODS_NO_CODE", "H|U|V");
    cfg_set("TOTK_MODS_DIR", root);
    cfg_set("TOTK_MODS_ORDER", "");
    cfg_set("TOTK_MODS_DISABLED", "");
    mods_rescan();
    mods_scan();
    {
        ModInfo *h = by_name("H"), *im = by_name("I"), *um = by_name("U"), *vm = by_name("V");
        CHECK(h && im && um && vm, "per-mod scan: four mods");
        if (h && im && um && vm) {
            CHECK(h->problem == MOD_OK && h->no_code && EQ(h->code, "subsdk9"),
                  "its own switch: RomFS + subsdk9 is used without the code module");
            CHECK(im->problem == MOD_PLUGIN && !im->no_code, "a mod without the switch stays off");
            CHECK(um->problem == MOD_OK && um->unsupported == 1 && um->note[0],
                  "its own switch: RomFS + an unsupported patch file is used without that file");
            CHECK(vm->problem == MOD_EXEFS_UNSUPPORTED, "an unsupported patch file and nothing else stays off");
            int ii = 0;
            while (mods_at(ii) != im) ii++;
            mods_set_no_code(ii, 1);
            CHECK(EQ(cfg_get("TOTK_MODS_NO_CODE"), "H|I|U|V") && mods_changed(), "the switch writes mods_no_code");
        }
    }
    cfg_set("TOTK_MODS_NO_CODE", "");
    cfg_set("TOTK_MODS_WITHOUT_CODE", "0");
    mods_rescan();
    mods_scan();
    CHECK(by_name("U") && by_name("U")->problem == MOD_EXEFS_UNSUPPORTED, "without the switch an unsupported file "
                                                                           "keeps the whole mod off");
    remove_tree(root);
    plat_file_mkdir_p(root);
    for (size_t i = 0; i < 5; i++) put(root, files[i]);
    mods_probe_cache("", "");
    cfg_set("TOTK_MODS_DIR", root);
    cfg_set("TOTK_MODS_ORDER", "");
    cfg_set("TOTK_MODS_DISABLED", "");
    cfg_set("TOTK_MODS_WITHOUT_CODE", "1");
    mods_rescan();
    mods_scan();
    ModInfo *e = by_name("E"), *h = by_name("H"), *im = by_name("I");
    CHECK(e && h && im, "without-code scan: three mods");
    if (e && h && im) {
        CHECK(e->problem == MOD_PLUGIN, "mods_without_code: a mod with only a code module stays off");
        CHECK(h->problem == MOD_OK && EQ(h->code, "subsdk9"), "mods_without_code: RomFS + subsdk9 is used without it");
        CHECK(im->problem == MOD_OK && EQ(im->code, "main"), "mods_without_code: RomFS + replaced main is used");
    }
    cfg_set("TOTK_MODS_WITHOUT_CODE", "0");
    mods_rescan();
    mods_scan();
    h = by_name("H");
    CHECK(h && h->problem == MOD_PLUGIN && !h->without_code, "without mods_without_code a mod with a code module stays "
                                                              "off");
    cfg_set("TOTK_MODS_WITHOUT_CODE", "");
    mods_probe_cache(NULL, NULL);
    remove_tree(root);
}

// Two folder mods that ship the same pack or data file ask for the setup's merge (mods.c folder_merge_conflicts), as a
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
    CHECK(mods_merge_pending(&key) == 0, "folder mods sharing only audio, textures and the size table: no merge");
    put(root, "A/romfs/RSDB/ActorInfo.Product.121.rstbl.byml.zs");
    put(root, "C/romfs/RSDB/ActorInfo.Product.121.rstbl.byml.zs");
    mods_rescan();
    mods_scan();
    uint32_t k1 = 0;
    CHECK(mods_merge_pending(&k1) == 2, "two folder mods sharing a data table ask for the merge");
    cfg_set("TOTK_MODS_ORDER", "C|A|B");
    mods_rescan();
    mods_scan();
    uint32_t k2 = 0;
    CHECK(mods_merge_pending(&k2) == 2 && k2 != k1, "another order asks for another merge");
    cfg_set("TOTK_MODS_DISABLED", "C");
    mods_rescan();
    mods_scan();
    key = 0;
    CHECK(mods_merge_pending(&key) == 0, "the other mod switched off: no merge");
    // The game's text is a layer under the mods (mods.c folder_needs_text_base): one folder mod whose messages miss the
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
            CHECK(mods_merge_pending(&key) == cases[i].want, cases[i].what);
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
        CHECK(k_es != k_ja, "another language asks for another merge");
        cfg_set("TOTK_LANG", "es");
        put(root, "A/romfs/Mals/EUes.Product.121.sarc.zs");
        mods_rescan();
        mods_scan();
        key = 0;
        CHECK(mods_merge_pending(&key) == 0, "a folder mod with its own Spanish archive in Spanish: no merge");
        char p[2048];
        snprintf(p, sizeof p, "%s/A/romfs/Mals/EUes.Product.121.sarc.zs", root);
        plat_fs_unlink(p);
        snprintf(p, sizeof p, "%s/A/romfs/Mals/USen.Product.121.sarc.zs", root);
        plat_fs_unlink(p);
        cfg_set("TOTK_LANG", was);
        cfg_set("TOTK_MODS_DISABLED", "C");
    }
    // The imported Portuguese text is a layer under the mods (mods.c folder_merge_conflicts): with Portuguese chosen on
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
        CHECK(mods_merge_pending(&key) == 0, "one folder mod with messages, no Portuguese import: no merge");
        char dir[1100];
        snprintf(dir, sizeof dir, "%s", stamp);
        *strrchr(dir, '/') = 0;
        plat_file_mkdir_p(dir);
        plat_file_write(stamp, "probe", 5);
        mods_rescan();
        mods_scan();
        key = 0;
        CHECK(mods_merge_pending(&key) == 0, "the Portuguese import in English: no merge");
        cfg_set("TOTK_LANG", "pt-BR");
        mods_rescan();
        mods_scan();
        key = 0;
        CHECK(mods_merge_pending(&key) == 1, "one folder mod's messages on the Portuguese import ask for the merge");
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

// s ends in tail, either path separator matching either.
static int ends_with(const char *s, const char *tail) {
    size_t n = strlen(s), t = strlen(tail);
    if (n < t) return 0;
    for (size_t i = 0; i < t; i++) {
        char a = s[n - t + i], b = tail[i];
        if (a == '\\') a = '/';
        if (b == '\\') b = '/';
        if (a != b) return 0;
    }
    return 1;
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
    CHECK(plugin_writes_heapdef(writes, n, 0, 121) == 1, "ZGW 1.2.1 HeapDef hook detected");
    CHECK(plugin_writes_heapdef(writes, n, 1, 121) == 0, "unrelated plugin on 1.2.1 does not touch HeapDef");
    CHECK(plugin_writes_heapdef(writes, n, 1, 143) == 0, "unrelated plugin on 1.4.3 does not touch HeapDef");
    CHECK(plugin_writes_heapdef(writes, n, 2, 121) == 1, "unrecognised 1.2.1 HeapDef hooker detected");
    CHECK(plugin_writes_heapdef(writes, n, 2, 143) == 0, "1.2.1 HeapDef offset does not trigger on 1.4.3");
    CHECK(plugin_writes_heapdef(writes, n, 3, 143) == 1, "unrecognised 1.4.3 HeapDef hooker detected");
    CHECK(plugin_writes_heapdef(writes, n, 4, 110) == 1, "unrecognised 1.1.0 HeapDef hooker detected");
    CHECK(plugin_writes_heapdef(writes, n, 1, 999) == 1, "unknown game version stays conservative");
}

// Several mod patches of one mod (mods.c, mod patches): their order, their defaults and switches, and a stale one that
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
    CHECK(m && m->patch_count == NMADE, "four patches of one mod");
    if (m && m->patch_count == NMADE) {
        const ModPatch *p = m->patches;
        CHECK(EQ(p[0].id, "probe-c") && EQ(p[1].id, "probe-a") && EQ(p[2].id, "probe-b") && EQ(p[3].id, "probe-d"),
              "patches go by order=, then by folder name");
        CHECK(EQ(p[0].label, "probe-c") && EQ(p[1].label, "A") && EQ(p[2].desc, "What B does") && !p[1].desc[0],
              "a patch's label and description");
        CHECK(p[0].state == MOD_PATCH_ON && p[1].state == MOD_PATCH_ON, "a patch is on by default");
        CHECK(p[2].state == MOD_PATCH_OFF, "default=off: off until it is switched on");
        CHECK(p[3].state == MOD_PATCH_STALE, "a patch made from another file is stale");
        snprintf(path, sizeof path, "%s/probe-b", base);
        CHECK(!mods_patch_maps_used(path), "the material maps of a patch that is off by default stay out");
        CHECK(!mods_changed(), "patches: nothing changed after the scan");
        mods_set_patch(0, 2, 1);
        CHECK(p[2].state == MOD_PATCH_ON && mods_changed(), "one patch switched on");
        CHECK(mods_patch_maps_used(path), "and its material maps with it");
        CHECK(EQ(cfg_get("TOTK_MOD_PATCHES_ON"), "probe-b|probe-d"), "mod_patches_on keeps a stale patch's switch");
        mods_set_patch(0, 1, 0);
        CHECK(EQ(cfg_get("TOTK_MOD_PATCHES_OFF"), "probe-a") && p[0].state == MOD_PATCH_ON, "only that patch goes off");
        mods_set_patch(0, 3, 1);
        CHECK(p[3].state == MOD_PATCH_STALE, "a stale patch stays off");
        mods_rescan();
        mods_scan();
        m = by_name("P");
        CHECK(m && m->patch_count == NMADE && m->patches[1].state == MOD_PATCH_OFF && m->patches[2].state == MOD_PATCH_ON,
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
        CHECK(z && z->patch_count == NCODE && EQ(z->patches[0].id, "zgw-auto-gear") && EQ(z->patches[NCODE - 1].id, "zgw-pose-wheel") &&
                  z->patches[0].state == MOD_PATCH_OFF && z->patches[NCODE - 1].state == MOD_PATCH_OFF,
              "the code patches: under a mod with ZGW's pose menu, off by default");
        CHECK(files && !files->patch_count, "not under one without its plugin");
        for (int i = 0; z && z->patch_count == NCODE && i < mods_count(); i++)
            if (mods_at(i) == z) mods_set_patch(i, NCODE - 1, 1);
        CHECK(z && z->patch_count == NCODE && z->patches[NCODE - 1].state == MOD_PATCH_ON && z->patches[0].state == MOD_PATCH_OFF && !mods_changed(),
              "one switches without the other and without a restart");
        CHECK(EQ(cfg_get("TOTK_MOD_PATCHES_ON"), "zgw-pose-wheel"), "mod_patches_on names it");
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
    char *cut = strrchr(root, '/'), *back = strrchr(root, '\\');
    if (back > cut) cut = back;
    if (!cut) return 1;
    strcpy(cut + 1, "mods-probe");
    CHECK(mods_zgw_name("ZGW") && mods_zgw_name("zgw") && mods_zgw_name("ZGW-1.0.8.tkcl") && mods_zgw_name("ZGW 1.0.8"),
          "ZGW's folder and archive names are ZGW");
    CHECK(!mods_zgw_name("ZGWX") && !mods_zgw_name("ZG") && !mods_zgw_name("") && !mods_zgw_name("My ZGW addon"),
          "other names are not ZGW");
    mods_probe_plugins(refused_plugins(), "");   // not the build's own plugins.status
    remove_tree(root);
    plat_file_mkdir_p(root);
    static const char *const files[] = {
        "A/romfs/x.bin", "B/atmosphere/contents/0100F2C0115B6000/romfs/x.bin",
        "C/contents/0100F2C0115B6000/romfs/y.bin", "D/exefs/main.pchtxt", "E/exefs/subsdk9", "F/romfs/",
        "G/romfs/z.bin", "G/exefs/1234.ips", "Ultra \xD0\x96/romfs/u.bin",
        "H/romfs/h.bin", "H/exefs/subsdk9", "I/romfs/i.bin", "I/exefs/main", "J/cheats/0123456789ABCDEF.txt",
        "K/romfslite/k.bin", "L/romfs/l.bin", "L/cheats/0123456789ABCDEF.txt", "L/exefs/main.npdm",
        "O/RomfsLiteEX/TKMM001/a.bin", "O/RomfsLiteEX/TKMM002/b.bin", "O/exefs/subsdk2", "O/romfs/old.bin",
    };
    for (size_t i = 0; i < sizeof files / sizeof *files; i++) put(root, files[i]);
    // an IPS file for this game's main (any file counts as one when main cannot be read), in Atmosphere's layout
    char ips[160];
    snprintf(ips, sizeof ips, "M/atmosphere/exefs_patches/x/%s.ips", *mods_main_build_id() ? mods_main_build_id() : "0");
    put(root, ".texpack-import-123/romfs/TexToGo/pending.txtg");
    // Which RomFS is textures and nothing else (the online room's mod set leaves those out).
    static const struct { const char *files[3]; int only; } packs[] = {
        {{"TexToGo/a.txtg", "System/HeapSize/h.zs", "System/Resource/r.zs"}, 1}, {{"TexToGo/a.txtg"}, 1},
        {{"TexToGo/a.txtg", "Pack/p.zs"}, 0}, {{"TexToGo/a.txtg", "System/Other/o.zs"}, 0}, {{"System/Resource/r.zs"}, 0},
        {{"TexToGo/a.txtg", "System/loose.zs"}, 0},
    };
    for (size_t i = 0; i < sizeof packs / sizeof *packs; i++) {
        char at[512], file[128];
        for (int k = 0; k < 3 && packs[i].files[k]; k++) {
            snprintf(file, sizeof file, ".texpack-import-only%zu/%s", i, packs[i].files[k]);
            put(root, file);
        }
        snprintf(at, sizeof at, "%s/.texpack-import-only%zu", root, i);
        CHECK(texpacks_only(at) == packs[i].only, "a pack of textures only is told from a mod with other files");
    }
    put(root, "N.zip");   // a packed archive: listed with MOD_PACKED, nothing in it used
    put(root, ips);

    cfg_set("TOTK_MODS_DIR", root);
    cfg_set("TOTK_MODS_ORDER", "B|A|Gone");
    cfg_set("TOTK_MODS_DISABLED", "C");
    mods_scan();

    static const char *const order[] = {"B", "A", "C", "D", "E", "F", "G", "H", "I", "J", "K", "L", "M",
                                        "N.zip", "O", "Ultra \xD0\x96"};
    enum { N = sizeof order / sizeof *order };
    CHECK(mods_count() == N, "fifteen mod folders and a packed archive");
    int in_order = mods_count() == N;
    for (int i = 0; in_order && i < N; i++) in_order = EQ(mods_at(i)->name, order[i]);
    CHECK(in_order, "order: mods_order first, the rest by name");
    if (mods_count() == N && in_order) {
        ModInfo *a = mods_at(1), *b = mods_at(0), *c = mods_at(2), *d = mods_at(3), *e = mods_at(4), *f = mods_at(5),
                *g = mods_at(6), *hm = mods_at(7), *im = mods_at(8), *jm = mods_at(9), *km = mods_at(10),
                *lm = mods_at(11), *mm = mods_at(12), *zm = mods_at(13), *om = mods_at(14), *u = mods_at(15);
        CHECK(hm->kind == (MOD_ROMFS | MOD_SUBSDK) && hm->problem == MOD_PLUGIN, "RomFS + subsdk plugin: unusable");
        CHECK(im->kind == (MOD_ROMFS | MOD_SUBSDK) && im->problem == MOD_PLUGIN, "RomFS + replaced exefs/main");
        CHECK(ends_with(b->romfs, "B/atmosphere/contents/0100F2C0115B6000/romfs"), "Atmosphere RomFS root");
        CHECK(ends_with(c->romfs, "C/contents/0100F2C0115B6000/romfs"), "contents RomFS root");
        CHECK(ends_with(a->romfs, "A/romfs") && a->kind == MOD_ROMFS && a->problem == MOD_OK, "plain RomFS mod");
        CHECK(!c->enabled && a->enabled && b->enabled && g->enabled && u->enabled, "mods_disabled switches C off");
        CHECK(d->kind == MOD_EXEFS && d->problem == MOD_EXEFS_OTHER && d->other_version == 1,
              "ExeFS patch mod without a build id: another version's");
        CHECK(e->problem == MOD_PLUGIN, "subsdk-only mod is a plugin mod");
        CHECK(f->problem == MOD_EMPTY, "empty RomFS folder");
        CHECK(g->kind == (MOD_ROMFS | MOD_EXEFS) && g->problem == MOD_OK && g->other_version == 1,
              "RomFS + another version's ExeFS patch: the RomFS is used");
        CHECK(mm->kind == MOD_EXEFS && mm->problem == MOD_EXEFS_LATER && mm->pending == 1,
              "an ExeFS patch for main the build lacks waits for the rebuild");
        CHECK(jm->kind == MOD_CHEATS && jm->problem == MOD_OK && ends_with(jm->cheats, "J/cheats"),
              "cheats-only mod");
        CHECK(km->kind == MOD_ROMFS && km->problem == MOD_OK && ends_with(km->romfs, "K/romfslite"), "TKMM romfslite");
        CHECK(lm->kind == (MOD_ROMFS | MOD_CHEATS) && lm->problem == MOD_OK, "RomFS + cheats, main.npdm is no code");
        CHECK(zm->kind == 0 && zm->problem == MOD_PACKED && !zm->romfs[0], "a .zip is listed as packed, not read");
        CHECK(om->problem == MOD_PARTS_LATER && !om->romfs[0] && !om->pending, "RomfsLiteEX parts wait for the setup");
        uint32_t parts_key = 0;
        CHECK(mods_merge_pending(&parts_key) >= 1 && parts_key, "RomfsLiteEX parts ask for the setup");
        CHECK(u->kind == MOD_ROMFS && ends_with(u->romfs, "Ultra \xD0\x96/romfs"), "Unicode folder name");
        CHECK(!mods_changed(), "nothing changed after the scan");

        mods_move(1, -1);
        CHECK(EQ(mods_at(0)->name, "A") && EQ(mods_at(1)->name, "B"), "move up");
        CHECK(EQ(cfg_get("TOTK_MODS_ORDER"), "A|B|C|D|E|F|G|H|I|J|K|L|M|N.zip|O|Ultra \xD0\x96"),
              "order written without the gone name");
        mods_move(0, -1);
        CHECK(EQ(mods_at(0)->name, "A"), "move up at the top does nothing");
        mods_move(N - 1, 1);
        CHECK(EQ(mods_at(N - 1)->name, "Ultra \xD0\x96"), "move down at the bottom does nothing");
        mods_set_enabled(2, 1);
        const char *dis = cfg_get("TOTK_MODS_DISABLED");
        CHECK(mods_at(2)->enabled && (!dis || !*dis), "switching C on empties mods_disabled");
        mods_set_enabled(0, 0);
        CHECK(EQ(cfg_get("TOTK_MODS_DISABLED"), "A"), "switching A off writes it");
        CHECK(mods_changed(), "changes seen");
    }
    probe_data(root);
    probe_without_code(root);
    probe_code(root);
    probe_plugins(root);
    probe_folder_merge(root);
    probe_plugin_heap();
    probe_patches(root);
    mods_probe_plugins(NULL, NULL);
    printf("mods: %s\n", fails ? "FAIL" : "ok");
    int table = restbl_probe();
    return fails || table ? 1 : 0;
}
