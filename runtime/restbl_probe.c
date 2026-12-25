// The entries of the members of the mods' packs (restbl.c restbl_pack_raise), on archives and tables of its own; part
// of --probe-mods (mods_probe.c). Needs no game files.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "restbl.h"
#include "dialogue_hint.h"
#include "hud_elements.h"

static int fails;
#define CHECK(c, what) do { if (!(c)) { fails++; fprintf(stderr, "FAIL restbl: %s\n", what); } } while (0)

// A member of a probe archive: its name and size; a .zs member is a zstd frame header recording `content` bytes:
// fcs 4, a frame with a window descriptor and a 4-byte field; 2, a single-segment frame with a 2-byte field holding
// content - 256.
typedef struct { const char *name; size_t size, content; int fcs; } Member;

static void wr16(uint8_t *p, unsigned v) { p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8); }
static void wr32(uint8_t *p, uint32_t v) { wr16(p, v & 0xffff), wr16(p + 2, v >> 16); }

// A SARC archive of the members m[0..n); unnamed: the index of a member without a name, -1 for none. malloc'd.
static uint8_t *sarc(const Member *m, int n, int unnamed, size_t *out_n) {
    size_t names = 0, data = 0;
    for (int i = 0; i < n; i++) names += (strlen(m[i].name) + 4) & ~(size_t)3, data += (m[i].size + 7) & ~(size_t)7;
    size_t sfat = 0x14, sfnt = sfat + 12 + 16 * (size_t)n, start = (sfnt + 8 + names + 15) & ~(size_t)15;
    size_t total = start + data;
    uint8_t *p = calloc(1, total);
    if (!p) return NULL;
    memcpy(p, "SARC", 4), wr16(p + 4, 0x14), wr16(p + 6, 0xfeff);
    wr32(p + 8, (uint32_t)total), wr32(p + 12, (uint32_t)start);
    memcpy(p + sfat, "SFAT", 4), wr16(p + sfat + 4, 12), wr16(p + sfat + 6, (unsigned)n), wr32(p + sfat + 8, 0x65);
    memcpy(p + sfnt, "SFNT", 4), wr16(p + sfnt + 4, 8);
    size_t name_at = 0, data_at = 0;
    for (int i = 0; i < n; i++) {
        uint8_t *node = p + sfat + 12 + 16 * (size_t)i, *d = p + start + data_at;
        wr32(node + 4, i == unnamed ? 0 : 0x01000000u | (uint32_t)(name_at / 4));
        wr32(node + 8, (uint32_t)data_at), wr32(node + 12, (uint32_t)(data_at + m[i].size));
        memcpy(p + sfnt + 8 + name_at, m[i].name, strlen(m[i].name));
        memset(d, 0x5a, m[i].size);
        if (m[i].fcs == 4) wr32(d, 0xFD2FB528u), d[4] = 0x80, d[5] = 0x58, wr32(d + 6, (uint32_t)m[i].content);
        if (m[i].fcs == 2) wr32(d, 0xFD2FB528u), d[4] = 0x60, wr16(d + 5, (unsigned)(m[i].content - 256));
        name_at += (strlen(m[i].name) + 4) & ~(size_t)3;
        data_at += (m[i].size + 7) & ~(size_t)7;
    }
    *out_n = total;
    return p;
}

// An empty table with the entries keys[i] = sizes[i].
static Restbl *table(const char *const *keys, const uint32_t *sizes, int n) {
    uint8_t head[22] = "RESTBL";
    wr32(head + 6, 1), wr32(head + 10, 160), wr32(head + 14, 0), wr32(head + 18, 0);
    Restbl *t = restbl_parse(head, sizeof head);
    for (int i = 0; t && i < n; i++) restbl_raise(t, keys[i], sizes[i]);
    return t;
}

static uint32_t get(const Restbl *t, const char *key) {
    uint32_t v = 0;
    return restbl_get(t, key, &v) ? v : 0;
}

static int visited;
static void count(const char *name, const uint8_t *data, size_t size, void *ctx) {
    (void)name, (void)data, (void)size, (void)ctx;
    visited++;
}

static int notes;
static void note(const char *key, uint32_t was, uint32_t now, void *ctx) {
    (void)key, (void)ctx;
    notes += now > was;
}

// A minimal layout with one unrelated picture and both parts of the speech bubble hint.
static void probe_balloon(void) {
    uint8_t layout[20 + 3 * 104] = {0}, expected[sizeof layout];
    memcpy(layout, "FLYT", 4);
    wr16(layout + 4, 0xfeff);
    wr16(layout + 6, 20);
    wr32(layout + 12, sizeof layout);
    wr16(layout + 16, 3);
    const char *names[] = {"P_ChallengeMarkSh_00", "P_Base_00", "P_ChallengeMark_00"};
    for (int i = 0; i < 3; i++) {
        uint8_t *s = layout + 20 + i * 104;
        memcpy(s, "pic1", 4);
        wr32(s + 4, 104);
        memcpy(s + 12, names[i], strlen(names[i]));
        memset(s + 76, 0x40, 8);
    }
    memcpy(expected, layout, sizeof layout);
    memset(expected + 20 + 76, 0, 8);
    memset(expected + 20 + 208 + 76, 0, 8);
    CHECK(hide_balloon_hint(layout, sizeof layout) && !memcmp(layout, expected, sizeof layout),
          "dialogue hint changes only the two picture sizes");
    memset(layout + 20 + 76, 0x40, 8);
    uint8_t *last = layout + 20 + 208;
    last[12] = 'X';
    CHECK(!hide_balloon_hint(layout, sizeof layout) && layout[20 + 76], "missing mark keeps its shadow");
    memcpy(last + 12, names[0], strlen(names[0]) + 1);
    CHECK(!hide_balloon_hint(layout, sizeof layout) && layout[20 + 76], "ambiguous shadow leaves the layout alone");
    wr32(last + 4, 105);
    CHECK(!hide_balloon_hint(layout, sizeof layout) && layout[20 + 76], "reject oversized layout section");
}

// A layout with the sensor's two panes and an unrelated one: both sensor panes lose their scale, nothing else changes;
// one missing pane leaves the layout alone.
static void probe_hud_panes(void) {
    uint8_t layout[20 + 3 * 84] = {0}, expected[sizeof layout];
    memcpy(layout, "FLYT", 4);
    wr16(layout + 4, 0xfeff);
    wr16(layout + 6, 20);
    wr32(layout + 12, sizeof layout);
    wr16(layout + 16, 3);
    const char *names[] = {"N_Sensor_01", "N_Noise_00", "N_Sensor_00"};
    for (int i = 0; i < 3; i++) {
        uint8_t *s = layout + 20 + i * 84;
        memcpy(s, "pan1", 4);
        wr32(s + 4, 84);
        memcpy(s + 12, names[i], strlen(names[i]));
        memset(s + 68, 0x3f, 16);
    }
    memcpy(expected, layout, sizeof layout);
    memset(expected + 20 + 68, 0, 8);
    memset(expected + 20 + 168 + 68, 0, 8);
    const HudElement *sensor = &hud_elements[HUD_EL_SENSOR];
    CHECK(hud_hide_panes(layout, sizeof layout, sensor) && !memcmp(layout, expected, sizeof layout),
          "HUD sensor zeroes the scale of its two panes only");
    memset(layout + 20 + 68, 0x3f, 8);
    memset(layout + 20 + 168 + 68, 0x3f, 8);
    layout[20 + 168 + 12] = 'X';
    CHECK(!hud_hide_panes(layout, sizeof layout, sensor) && layout[20 + 68] == 0x3f,
          "HUD element with a missing pane leaves the layout alone");
}

// An animation with the four minimap clip panes, each with an x curve 0 -> 765 over frames 0 and 1, and a y curve:
// only the x key at frame 1 moves.
static void probe_hud_minimap(void) {
    enum { ENT = 32 + 4, TAG = 8 + 8, CUR = 12 + 24, ONE = ENT + TAG + 2 * CUR, PAI = 20 + 16, N = 20 + PAI + 4 * ONE };
    uint8_t a[N] = {0}, expected[N];
    memcpy(a, "FLAN", 4);
    wr16(a + 4, 0xfeff);
    wr16(a + 6, 20);
    wr32(a + 12, N);
    wr16(a + 16, 1);
    uint8_t *pai = a + 20;
    memcpy(pai, "pai1", 4);
    wr32(pai + 4, N - 20);
    wr16(pai + 8, 1);
    wr16(pai + 14, 4);
    wr32(pai + 16, 20);
    float x[2][3] = {{0, 0, 0}, {1, 765, 0}}, y[2][3] = {{0, 0, 0}, {1, -360, 0}};
    for (int e = 0; e < 4; e++) {
        size_t eo = PAI + (size_t)e * ONE;
        wr32(pai + 20 + 4 * e, (uint32_t)eo);
        uint8_t *ent = pai + eo;
        snprintf((char *)ent, 28, "N_Cut_0%d", e);
        ent[28] = 1;
        wr32(ent + 32, ENT);
        uint8_t *tag = ent + ENT;
        memcpy(tag, "FLPA", 4);
        tag[4] = 2;
        wr32(tag + 8, TAG);
        wr32(tag + 12, TAG + CUR);
        for (int c = 0; c < 2; c++) {
            uint8_t *cur = tag + TAG + c * CUR;
            cur[1] = (uint8_t)c, cur[2] = 2;
            wr16(cur + 4, 2);
            wr32(cur + 8, 12);
            memcpy(cur + 12, c ? y : x, sizeof x);
        }
    }
    memcpy(expected, a, N);
    for (int e = 0; e < 4; e++) {
        float moved = 765 + HUD_MINIMAP_SHIFT;
        memcpy(expected + 20 + PAI + e * ONE + ENT + TAG + 12 + 12 + 4, &moved, 4);
    }
    CHECK(hud_hide_minimap(a, N) && !memcmp(a, expected, N), "HUD minimap moves only the minimap end of the x keys");
    expected[20 + PAI + 3 * ONE + 7] = '9';   // N_Cut_09: one clip pane missing
    memcpy(a, expected, N);
    CHECK(!hud_hide_minimap(a, N) && !memcmp(a, expected, N),
          "HUD minimap with a clip pane missing leaves the animation alone");
}

// A BYML table {Rows: [{Name: ""} x rows]}: 1 + 2 * rows items. Into p (at least 40 + 17 * rows bytes); its size.
static size_t byml_rows(uint8_t *p, int rows) {
    size_t arr = 28, vals = (arr + 4 + (size_t)rows + 3) & ~(size_t)3, row = vals + 4 * (size_t)rows;
    memset(p, 0, row + 12 * (size_t)rows);
    memcpy(p, "YB", 2), wr16(p + 2, 7), wr32(p + 12, 16);
    wr32(p + 16, 0xC1 | 1u << 8), wr32(p + 20, 0), p[23] = 0xC0, wr32(p + 20 + 4, (uint32_t)arr);
    wr32(p + arr, 0xC0 | (uint32_t)rows << 8);
    for (int i = 0; i < rows; i++) {
        size_t h = row + 12 * (size_t)i;
        p[arr + 4 + i] = 0xC1;
        wr32(p + vals + 4 * (size_t)i, (uint32_t)h);
        wr32(p + h, 0xC1 | 1u << 8), wr32(p + h + 4, 1), p[h + 7] = 0xA0;
    }
    return row + 12 * (size_t)rows;
}

static void probe_byml(void) {
    uint8_t a[256], b[256];
    size_t an = byml_rows(a, 3), bn = byml_rows(b, 5);
    CHECK(restbl_byml_nodes(a, an) == 7 && restbl_byml_nodes(b, bn) == 11, "BYML items: rows and their entries");
    CHECK(!restbl_byml_nodes((const uint8_t *)"SARC", 4) && !restbl_byml_nodes(a, 20), "not a BYML table, or cut short");
    CHECK(restbl_grow_byml("Game/T.bgyml", 7000, 7100, a, an, b, bn) == 12000,
          "a BYML resource that gained rows: its entry grows with its items and a quarter more, 32-byte steps");
    CHECK(restbl_grow_byml("Game/T.bgyml", 7000, 13000, a, an, b, bn) == 13000, "a larger growth by bytes stays");
    CHECK(restbl_grow_byml("Game/T.bgyml", 7000, 7100, b, bn, a, an) == 7100, "a table that lost rows: by bytes");
    CHECK(restbl_grow_byml("AI/T.ainb", 7000, 7100, a, an, b, bn) == 7100, "not a BYML resource: by bytes");
}

// A mesh codec file's entry follows the unpacked size in its header, not the compressed size alone.
static void probe_mesh_codec(void) {
    static const char key[] = "Model/Mesh.bfres";
    uint8_t h[RESTBL_MC_HEAD] = {'M', 'C', 'P', 'K', 1, 1};
    wr32(h + 8, 0x22ac);
    CHECK(restbl_mc_size(h, sizeof h) == 0x115000, "a mesh codec header: its unpacked size");
    CHECK(!restbl_mc_size(h, sizeof h - 1) && !restbl_mc_size((const uint8_t *)"FRES12345678", 12),
          "cut short, or no mesh codec header");
    // compressed 74,977 -> 520,090 bytes, but unpacked 212,992 -> 1,720,320: in proportion the entry is too small
    uint32_t guess = restbl_grow(key, 238544, 74977, 520090, 1);
    CHECK(guess < 1720320, "a model that packs better than the game's: the guess is below its unpacked size");
    CHECK(restbl_grow_mc(key, 238544, guess, 212992, 1720320) == 2499552, "its entry grows with the unpacked size");
    CHECK(restbl_grow_mc(key, 238544, 238544, 212992, 204800) == 238544, "a model that shrinks keeps its entry");
    CHECK(restbl_grow_mc(key, 0, 24576, 0, 1720320) == 2588672, "a model the game lacks: the estimate of its type");
    CHECK(restbl_grow_mc(key, 238544, 5000000, 212992, 1720320) == 5000000 &&
              restbl_grow_mc(key, 238544, guess, 212992, 0) == guess,
          "a larger guess stays, and any guess when the header cannot be read");
}

int restbl_probe(void) {
    fails = 0;
    probe_mesh_codec();
    probe_balloon();
    probe_hud_panes();
    probe_hud_minimap();
    probe_byml();
    static const char *const keys[] = {"AI/Grow.root.ainb", "AI/Same.root.ainb", "AI/Shrink.root.ainb",
                                       "Component/Shared.bgyml", "Model/Mesh.bfres", "AI/Zs.ainb", "AI/Zs2.ainb"};
    static const uint32_t sizes[] = {13512, 5000, 6000, 9000, 30000, 4400, 3500};
    // The game's copy: an .ainb member a mod grows (by 288 bytes, past its entry's slack), one it keeps, one it
    // shrinks, one the table does not size, a mesh codec member and two compressed ones.
    static const Member orig[] = {{"AI/Grow.root.ainb", 13088, 0, 0}, {"AI/Same.root.ainb", 4600, 0, 0},
                                  {"AI/Shrink.root.ainb", 5600, 0, 0}, {"AI/NotSized.ainb", 100, 0, 0},
                                  {"Model/Mesh.bfres.mc", 1000, 0, 0}, {"AI/Zs.ainb.zs", 64, 4000, 4},
                                  {"AI/Zs2.ainb.zs", 64, 3900, 2}};
    // The mod's copy: those, plus members new to the pack (one the game sizes elsewhere, one it lacks, a streamed one).
    static const Member mod[] = {{"AI/Grow.root.ainb", 13376, 0, 0}, {"AI/Same.root.ainb", 4600, 0, 0},
                                 {"AI/Shrink.root.ainb", 5000, 0, 0}, {"AI/NotSized.ainb", 300, 0, 0},
                                 {"Component/New/X.bgyml", 1000, 0, 0}, {"Component/Shared.bgyml", 2000, 0, 0},
                                 {"Sound/Stream.bwav", 500, 0, 0}, {"Model/Mesh.bfres.mc", 1500, 0, 0},
                                 {"AI/Zs.ainb.zs", 64, 4500, 4}, {"AI/Zs2.ainb.zs", 64, 4200, 2}};
    size_t on = 0, mn = 0;
    uint8_t *op = sarc(orig, 7, -1, &on), *mp = sarc(mod, 10, 4, &mn);   // the mod's New/X has no name: left alone
    Restbl *base = table(keys, sizes, 7), *t = table(keys, sizes, 7);
    CHECK(op && mp && base && t, "probe archives and tables");
    if (op && mp && base && t) {
        visited = 0;
        CHECK(restbl_sarc_each(mp, mn, count, NULL) && visited == 9, "SARC members: every named one");
        int r = restbl_pack_raise(t, base, mp, mn, op, on, note, NULL);
        CHECK(r == 5 && notes == 5, "five entries raised, each noted");
        CHECK(get(t, "AI/Grow.root.ainb") == 13824, "a member that grew: its entry plus the growth, 32-byte steps");
        CHECK(get(t, "AI/Same.root.ainb") == 5000 && get(t, "AI/Shrink.root.ainb") == 6000,
              "members that kept or lost bytes keep their entries");
        CHECK(!get(t, "AI/NotSized.ainb"), "a member the game sizes without the table gets no entry");
        CHECK(!get(t, "Component/New/X.bgyml"), "a member without a name is not looked up");
        CHECK(get(t, "Component/Shared.bgyml") == 16384, "a member new to the pack: the estimate of its type");
        CHECK(!get(t, "Sound/Stream.bwav"), "a streamed member new to the pack gets no entry");
        CHECK(get(t, "Model/Mesh.bfres") == 45000, "a mesh codec member's entry grows in proportion");
        CHECK(get(t, "AI/Zs.ainb") == 4928 && get(t, "AI/Zs2.ainb") == 3808,
              "a compressed member: the growth of the size its frame records (4- and 2-byte fields)");
        notes = 0;
        CHECK(restbl_pack_raise(t, base, mp, mn, op, on, note, NULL) == 0 && !notes, "a second pass raises nothing");
        Restbl *shipped = table(keys, (const uint32_t[]){20000, 5000, 6000, 9000, 30000, 4400, 3500}, 7);
        CHECK(shipped && restbl_pack_raise(shipped, base, mp, mn, op, on, NULL, NULL) == 4 &&
                  get(shipped, "AI/Grow.root.ainb") == 20000,
              "an entry a mod's own table raised further stays");
        restbl_free(shipped);
        Restbl *added = table(keys, sizes, 7);
        CHECK(added && restbl_pack_raise(added, base, mp, mn, NULL, 0, NULL, NULL) == 7 &&
                  get(added, "AI/Grow.root.ainb") == 24576 && get(added, "AI/NotSized.ainb") == 12288 &&
                  get(added, "AI/Zs2.ainb") == 16384 && get(added, "Model/Mesh.bfres") == 30000,
              "a pack the game lacks: every member gets the estimate of its type, an entry above it stays");
        restbl_free(added);
        CHECK(restbl_pack_raise(t, base, (const uint8_t *)"SARC", 4, NULL, 0, NULL, NULL) == -1 &&
                  restbl_pack_raise(t, base, mp, mn, mp, 0x20, NULL, NULL) == -1,
              "an archive that is not one, or whose game copy is cut short, raises nothing");
    }
    free(op);
    free(mp);
    restbl_free(base);
    restbl_free(t);
    printf("restbl: %s\n", fails ? "FAIL" : "ok");
    return fails;
}
