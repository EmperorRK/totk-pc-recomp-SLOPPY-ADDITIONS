// The start of the RomFS (runtime/rom_files.c, rom_folders.c, rom_mods.c, rom_patches.c, rom_sizes.c) on a small game made
// here: which folder of the port is loaded, which file wins a path, what the mods' files get in the size table, and which
// commands make a missing folder. Each start runs in a process of its own. No game files.
#include "platform/platform.h"

static int spawn(const char *const *argv, const char *cwd);
#define plat_spawn spawn
#include "rom_folders.c"
#undef plat_spawn
#define T_HOST
#include <zstd.h>

#include "files_test.h"
#include "input_map.h"
#include "mods.h"
#include "restbl.h"
#include "rom_files.h"
#include "sha256.h"

// ---- the settings
static char here[1000], profile[1100], install[1100];
static struct { const char *key, *value; } set[16];
static const char *value_of(const char *key) {
    for (int i = 0; i < 16; i++) if (set[i].key && !strcmp(set[i].key, key)) return set[i].value;
    return NULL;
}
static void setting(const char *key, const char *value) {
    int i = 0;
    while (set[i].key && strcmp(set[i].key, key)) i++;
    set[i].key = key, set[i].value = value;
}
static unsigned out_w = 1920, out_h = 1080;
static int prompts_pick;
const int rt_game_version = 121;
const char rt_port_version[] = "test";
const char *cfg_get(const char *k) { return value_of(k); }
const char *cfg_value(const char *k) { return value_of(k) ? value_of(k) : ""; }
int cfg_bool(const char *k) { return *cfg_value(k) == '1'; }
int rt_knob(const char *k, const char *d) { char key[80]; return snprintf(key, sizeof key, "TOTK_%s", k), *(value_of(key) ? value_of(key) : d) == '1'; }
const RtConfig *rt_config(void) { static RtConfig c; return c.profile = profile, &c; }
void mem_thaw(uintptr_t p, size_t n) { (void)p, (void)n; }
void res_wanted(unsigned o[2]) { o[0] = out_w, o[1] = out_h; }
void res_asked(unsigned o[2]) { res_wanted(o); }
int cfg_screen_size(unsigned o[2]) { return (void)o, 0; }
int res_wants_wide_overlay(const unsigned o[2]) { return o[0] * 9 != o[1] * 16; }
int cfg_shape_size(unsigned w, unsigned h, unsigned o[2]) {
    if (w * 9 == h * 16) return 0;
    if (w == 3440) o[0] = 2240, o[1] = 960;
    else if (w == 5120) o[0] = h == 2160 ? 2560 : 3840, o[1] = 1080;
    else o[0] = w, o[1] = h;
    return 1;
}
int input_prompts_pick(const char *p, const char *l) { return (void)p, (void)l, prompts_pick; }
const char *input_prompts_folder(int p, const char *l) {
    int label = l && strcmp(l, "nintendo");
    return p == PROMPTS_XBOX ? label ? "romfs-patches-xbox-label" : "romfs-patches-xbox"
         : p == PROMPTS_PLAYSTATION ? "romfs-patches-playstation" : p == PROMPTS_PC ? "romfs-patches-pc" : NULL;
}
int ov_pt_br_pack_active(void) { return value_of("ptbr") != NULL; }
int ov_pt_br_pack_path(char *b, size_t n) { return snprintf(b, n, "%s", value_of("ptbr")), 1; }
const char *char_model_drawn(void) { return ""; }
int char_model_sizes(Restbl *t) { return (void)t, 0; }
const char *mod_heaps_learned_file(void) { return NULL; }
int mod_heaps_restbl_learned(void (*raise)(const char *, int, void *), void *ctx) {
    if (value_of("learned")) raise("Font/F.bfarc", 3, ctx), raise("no/entry", 3, ctx);
    return 0;
}
void lw_count(int s, uint64_t n, uint64_t (*d)(void *), void *c) { (void)s, (void)n, (void)d, (void)c; }
void lw_count_end(int s) { (void)s; }

// ---- the mods
static ModInfo mod[6];
static int nmods, merged_owner = -1;
static char merged[1200];
static uint32_t conflict[6][6];
void mods_scan(void) {}
int mods_count(void) { return nmods; }
ModInfo *mods_at(int i) { return &mod[i]; }
const char *mods_merged_romfs(void) { return merged; }
int mods_merged_owner_index(void) { return merged_owner; }
void mods_conflict(int w, int l, ModPart p, uint32_t n) { (void)p, conflict[w - 50][l - 50] += n; }
void mods_conflicts_log(ModPart p) { (void)p; }
static ModInfo *add_mod(const char *name) {
    ModInfo *m = &mod[nmods];
    m->id = 50 + nmods++, m->kind = MOD_ROMFS, m->enabled = 1, m->patches = calloc(4, sizeof *m->patches);
    snprintf(m->name, sizeof m->name, "%s", name), snprintf(m->romfs, sizeof m->romfs, "%s/mods/%s", here, name);
    plat_file_mkdir_p(m->romfs);
    return m;
}
static ModPatch *add_patch(ModInfo *m, const char *id) {
    ModPatch *p = &m->patches[m->patch_count++];
    snprintf(p->id, sizeof p->id, "%s", id), snprintf(p->romfs, sizeof p->romfs, "%s/patch/%s", here, id);
    plat_file_mkdir_p(p->romfs);
    return p;
}

// ---- files
static void put(const char *folder, const char *name, const void *data, size_t n) {
    char path[1500];
    snprintf(path, sizeof path, "%s/%s", folder, name);
    *strrchr(path, '/') = 0, plat_file_mkdir_p(path), path[strlen(path)] = '/';
    uint64_t had_n = 0;
    void *had = plat_file_read(path, &had_n);
    int same = had && had_n == n && !memcmp(had, data, n);   // a file of an earlier turn keeps its times
    free(had);
    if (!same && !plat_file_write(path, data, n)) printf("FATAL cannot write %s\n", path), exit(9);
}
static void puts_in(const char *folder, const char *name, const char *text) { put(folder, name, text, strlen(text)); }
static const char *in(const char *a, const char *b) {   // a/b
    static char p[4][1300];
    static int i;
    return snprintf(p[i = (i + 1) % 4], sizeof *p, "%s/%s", a, b), p[i];
}
static void hex_of(const void *p, size_t n, char hex[65]) {
    uint8_t d[32];
    sha256(p, n, d);
    for (int i = 0; i < 32; i++) sprintf(hex + 2 * i, "%02x", d[i]);
}

// ---- archives, frames and the table
typedef struct { const char *name; const void *data; size_t size; } Item;
static uint8_t *sarc(const Item *m, int n, size_t *size) {   // the members in the order of their hashes
    int order[8];
    uint32_t hash[8];
    size_t names = 0, data = 0;
    for (int i = 0; i < n; i++) {
        hash[i] = 0;
        for (const char *c = m[i].name; *c; c++) hash[i] = hash[i] * 0x65 + (uint8_t)*c;
        int k = i;
        for (; k && hash[order[k - 1]] > hash[i]; k--) order[k] = order[k - 1];
        order[k] = i, names += (strlen(m[i].name) + 4) & ~3u, data += (m[i].size + 15) & ~15u;
    }
    size_t head = (0x20 + 16 * (size_t)n + 8 + names + 15) & ~15u;
    uint8_t *f = calloc(1, head + data), *row = f + 0x20;
    memcpy(f, "SARC", 4), t_le(f + 4, 0x14, 2), t_le(f + 6, 0xfeff, 2), t_le(f + 8, head + data, 4), t_le(f + 12, head, 4), t_le(f + 16, 0x100, 2);
    memcpy(f + 0x14, "SFAT", 4), t_le(f + 0x18, 12, 2), t_le(f + 0x1a, (uint64_t)n, 2), t_le(f + 0x1c, 0x65, 4);
    uint8_t *text = f + 0x20 + 16 * n + 8;
    memcpy(text - 8, "SFNT", 4), t_le(text - 4, 8, 2);
    for (size_t k = 0, at = 0, d = 0; k < (size_t)n; k++) {
        const Item *i = &m[order[k]];
        row = t_le(t_le(t_le(t_le(row, hash[order[k]], 4), 0x1000000 | at / 4, 4), d, 4), d + i->size, 4);
        strcpy((char *)text + at, i->name), memcpy(f + head + d, i->data, i->size);
        at += (strlen(i->name) + 4) & ~3u, d += (i->size + 15) & ~15u;
    }
    *size = head + data;
    return f;
}
static ZSTD_CDict *dictionary;
static void *frame(const void *p, size_t n, int with, size_t *size) {
    size_t cap = ZSTD_compressBound(n);
    void *z = malloc(cap);
    ZSTD_CCtx *c = ZSTD_createCCtx();
    *size = with ? ZSTD_compress_usingCDict(c, z, cap, p, n, dictionary) : ZSTD_compressCCtx(c, z, cap, p, n, 3);
    return ZSTD_freeCCtx(c), z;
}
// The packs' dictionary: zdict.h of libzstd, which the build's folder of headers lacks.
typedef struct { int level; unsigned loud, id; } FinalizeParams;
size_t ZDICT_finalizeDictionary(void *out, size_t cap, const void *content, size_t n, const void *samples, const size_t *sizes, unsigned count, FinalizeParams p);
static size_t make_dictionary(uint8_t *out, size_t cap, unsigned id) {
    static char text[40000];
    size_t sizes[200];
    uint64_t s = id;
    for (size_t i = 0; i < sizeof text; i++) text[i] = "abcdefgh /._"[t_rand(&s) % (i % 7 + 3)];
    for (int i = 0; i < 200; i++) sizes[i] = 200;
    size_t n = ZDICT_finalizeDictionary(out, cap, text, 4000, text, sizes, 200, (FinalizeParams){3, 0, id});
    CHECK(!ZSTD_isError(n), "no dictionary: %s", ZSTD_getErrorName(n));
    return n;
}
static uint32_t crc(const char *s) {
    uint32_t c = ~0u;
    for (; *s; s++) for (int b = 0, v = (uint8_t)*s; b < 8; b++, v >>= 1) c = c >> 1 ^ ((c ^ (uint32_t)v) & 1 ? 0xEDB88320u : 0);
    return ~c;
}
typedef struct { const char *key; uint32_t size; } Entry;
static uint8_t *table(const Entry *e, int n, size_t *size) {
    uint32_t h[16][2];
    for (int i = 0; i < n; i++) {
        uint32_t c = crc(e[i].key);
        int k = i;
        for (; k && h[k - 1][0] > c; k--) h[k][0] = h[k - 1][0], h[k][1] = h[k - 1][1];
        h[k][0] = c, h[k][1] = e[i].size;
    }
    uint8_t raw[22 + 16 * 8] = "RESTBL", *p = t_le(t_le(t_le(t_le(raw + 6, 1, 4), 160, 4), (uint64_t)n, 4), 0, 4);
    for (int i = 0; i < n; i++) p = t_le(t_le(p, h[i][0], 4), h[i][1], 4);
    return frame(raw, (size_t)(p - raw), 0, size);
}

// ---- the game
#define COMMON "UI/LayoutArchive/Common.Product.110.Nin_NX_NVN.blarc.zs"
#define TABLE "System/Resource/ResourceSizeTable.Product.121.rsizetable.zs"
#define OLD_TABLE "System/Resource/ResourceSizeTable.Product.110.rsizetable.zs"
#define EUEN "Mals/EUen.Product.121.sarc.zs"
#define USEN "Mals/USen.Product.121.sarc.zs"
static Item game[16];
static int ngame;
static uint8_t image[200000];
static size_t image_n;
static const char *start_name;
static int turn;
static void add_game(const char *name, const void *data, size_t n) { game[ngame++] = (Item){name, data, n}; }
static const Item *game_file(const char *name) {
    for (int i = 0; i < ngame; i++) if (!strcmp(game[i].name, name)) return &game[i];
    return NULL;
}
static const char small[300] = "a member of a pack";
static char large[9000] = "the same, much longer";

static void *pack_of(const void *data, size_t n, size_t *size) {
    size_t raw_n;
    uint8_t *raw = sarc(&(Item){"In/M.bgyml", data, n}, 1, &raw_n);
    void *z = frame(raw, raw_n, 1, size);
    return free(raw), z;
}

static void make_game(void) {
    static uint8_t dic[8000], dic2[8000];
    size_t dic_n = make_dictionary(dic, sizeof dic, 77), dic2_n = make_dictionary(dic2, sizeof dic2, 78), n, zn;
    dictionary = ZSTD_createCDict(dic, dic_n, 3);
    uint8_t *raw = sarc((Item[]){{"other.txt", "x", 1}, {"pack.zsdic", dic, dic_n}, {"bcett.byml.zsdic", dic2, dic2_n}}, 3, &n);
    add_game("Font/F.bfarc.zs", "font", 4), add_game(EUEN, "euen", 4), add_game(USEN, "usen", 4);
    void *z = pack_of(small, sizeof small, &zn);
    add_game("Pack/A.pack.zs", z, zn);
    z = frame(raw, n, 0, &zn);
    add_game("Pack/ZsDic.pack.zs", z, zn);
    z = table((Entry[]){{"Font/F.bfarc", 1000}, {"In/M.bgyml", 2000}, {"Pack/A.pack", 3000}, {"Data/D.byml", 4000}}, 4, &zn);
    add_game(TABLE, z, zn);
    add_game("TexToGo/T.0.txtg", "t0", 2), add_game("TexToGo/T.txtg", "t", 1);
    add_game(COMMON, "common", 6), add_game("x/D.byml", "d", 1);
    // the index and the image
    static uint8_t index[4000];
    size_t names = 24 + 24 * (size_t)ngame, at = 0;
    memcpy(index, "TOTKRFS1", 8), t_le(t_le(index + 8, (uint64_t)ngame, 8), names, 8);
    for (int i = 0; i < ngame; i++) {
        size_t len = strlen(game[i].name) + 1;
        t_le(t_le(t_le(t_le(index + 24 + 24 * i, image_n + 16, 8), game[i].size, 8), at, 4), len, 4);
        memcpy(index + names + at, game[i].name, len), memcpy(image + image_n + 16, game[i].data, game[i].size);
        at += len, image_n += 16 + game[i].size;
    }
    const char *wrong = rom_index_open(&rom, index, names + at, image_n);
    CHECK(!wrong, "the index: %s", wrong);
    image[0] = !strncmp(start_name, "verify", 6) && turn >= 3;   // another image from its third turn on
    put(here, "romfs.bin", image, image_n);
    rom_image_open(in(here, "romfs.bin"), image_n);
}

// ---- what the start decided
static char listed[8000];
// "name owner:file[+]" for each served file: the owner's name, the file's folder below the test's, + for an added one.
static const char *served(void) {
    char *p = listed;
    *p = 0;
    for (size_t k = 0; k < overlays.n; k++) {
        const Overlay *o = &overlays.at[k];
        const char *below = strncmp(o->path, here, strlen(here)) ? o->path : o->path + strlen(here) + 1;
        p += sprintf(p, "%s <- %s (%s)%s\n", o->name, below, rom_owner(o), o->file == ROM_NONE ? " +" : "");
    }
    return listed;
}
#define SERVED(name, path, owner) CHECK(strstr(served(), name " <- " path " (" owner ")"), "%s", listed)
#define NOT_SERVED(name) CHECK(!strstr(served(), name " <- "), "%s", listed)

static uint32_t entry(const char *key) {
    size_t n, raw_n;
    void *z = rom_served(TABLE, &n, NULL);
    uint8_t *raw = rom_unpack(z, n, &raw_n);
    Restbl *t = raw ? restbl_parse(raw, raw_n) : NULL;
    uint32_t v = 0;
    CHECK(t, "the served table cannot be read");
    if (t) restbl_get(t, key, &v), restbl_free(t);
    return free(z), free(raw), v;
}

// ---- the tool's commands
static struct { char line[3000]; } ran[8];
static int nran, spawn_fails;
static int spawn(const char *const *argv, const char *cwd) {
    CHECK(!strcmp(cwd, install), "it runs in %s", cwd);
    if (spawn_fails) return 0;
    char *p = ran[nran++ % 8].line;
    for (int i = 0; argv[i]; i++) p += sprintf(p, "%s%s ", strncmp(argv[i], here, strlen(here)) ? "" : ".", strncmp(argv[i], here, strlen(here)) ? argv[i] : argv[i] + strlen(here));
    return 1;
}
#define RAN(k, text) CHECK(nran > (k) && !strcmp(ran[k].line, text), "command %d of %d: %s", k, nran, ran[k].line)
#define HEAD "./install/py.exe ./install/kit/tools/make_romfs_patches.py --version v121 --romfs ./install/romfs --out "

static void tools(void) {
    puts_in(install, "build-cache/rebuild.txt", "py.exe\r\n-c\r\nx\r\nkit\r\nmore\r\n");
    puts_in(install, "py.exe", ""), puts_in(install, "kit/tools/make_romfs_patches.py", ""), puts_in(install, "romfs/romfs.bin", "");
    puts_in(install, "totk.ini", "");
}

// A folder of the port. Each file: name, content; the manifest is right unless `wrong` says what is not.
static void folder(const char *path, const Item *f, int n, const char *setting, const char *wrong) {
    char m[4000] = "# comment\n\n", sha[65], original[65] = "-", *p = m + strlen(m);
    for (int i = 0; i < n; i++) {
        const Item *g = game_file(f[i].name);
        put(path, f[i].name, f[i].data, f[i].size), hex_of(f[i].data, f[i].size, sha);
        if (g) hex_of(g->data, g->size, original);
        else strcpy(original, "-");
        if (!strcmp(wrong, "sha")) *sha = *sha == '0' ? '1' : '0';
        if (!strcmp(wrong, "original")) strcpy(original, sha);
        if (!strcmp(wrong, "dash")) strcpy(original, "-");
        p += sprintf(p, "%s\t%zu\t%s\t%s%s%s%s", f[i].name, f[i].size + !strcmp(wrong, "size"), sha, original, *setting ? "\t" : "", setting,
                     !strcmp(wrong, "line") ? "\nno row\n" : i % 2 ? "\r\n" : "\n");
    }
    puts_in(path, "manifest.tsv", m);
    if (!strcmp(wrong, "missing")) plat_file_delete(in(path, f[0].name));
}
#define FOLDER(name, ...) folder(in(install, name), (Item[]){__VA_ARGS__}, sizeof((Item[]){__VA_ARGS__}) / sizeof(Item), "", "")
#define T(name, text) {name, text, sizeof text - 1}

// ---- the starts
static void s_plain(void) {   // no folder, no mods
    rom_patches_load(), rom_sizes_build();
    CHECK(!overlays.n && !romfs_patches_loaded() && !romfs_prompts() && !nran, "%s", served());
    size_t n = 1;
    CHECK(!rom_served("no/file", &n, "-") && !n && strstr(t_log, "no/file missing; -"), "%s", t_log);
    void *p = rom_served(USEN, &n, "-");
    CHECK(p && n == 4 && !memcmp(p, "usen", 4), "the game's file");
}

static void s_mods(void) {   // who wins, and how it is counted
    ModInfo *top = add_mod("top"), *mid = add_mod("mid"), *low = add_mod("low"), *off = add_mod("off");
    off->enabled = 0;
    puts_in(top->romfs, "font/f.BFARC.zs", "top"), puts_in(top->romfs, "New/n.bin", "n"), puts_in(top->romfs, "A.Product.110.bin", "v");
    puts_in(mid->romfs, "Font/F.bfarc.zs", "mid"), puts_in(mid->romfs, USEN, "mid"), puts_in(mid->romfs, EUEN, "mid"), puts_in(mid->romfs, "New/n.bin", "n");
    puts_in(low->romfs, USEN, "low"), puts_in(low->romfs, EUEN, "low"), puts_in(low->romfs, COMMON, "low"), puts_in(low->romfs, "x/D.byml", "low");
    puts_in(off->romfs, "Pack/A.pack.zs", "off");
    ModPatch *one = add_patch(low, "one"), *two = add_patch(low, "two"), *idle = add_patch(low, "idle");
    idle->idle = 1;
    puts_in(one->romfs, COMMON, "one"), puts_in(one->romfs, "x/D.byml", "one"), puts_in(two->romfs, "x/D.byml", "two"), puts_in(two->romfs, USEN, "two");
    puts_in(idle->romfs, "Pack/A.pack.zs", "idle");
    merged_owner = 1, snprintf(merged, sizeof merged, "%s/merged", here), puts_in(merged, EUEN, "both");
    setting("TOTK_ROMFS_MODS", in(here, "list")), setting("ptbr", in(here, "pt/text"));
    folder(in(here, "list"), (Item[]){T(USEN, "list"), T("Pack/A.pack.zs", "list"), T(COMMON, "list")}, 3, "ai_turn_fix", "");
    puts_in(here, "pt/text", "pt");
    FOLDER("romfs-patches", T(COMMON, "port"), T("TexToGo/T.txtg", "port"), T("Port/p.bin", "port"));
    setting("TOTK_MOD_LAYOUT", "0");
    rom_patches_load();
    SERVED("Font/F.bfarc.zs", "mods/top/font/f.BFARC.zs", "top");
    SERVED("New/n.bin", "mods/top/New/n.bin", "top"), SERVED("A.Product.110.bin", "mods/top/A.Product.110.bin", "top");
    SERVED(EUEN, "merged/" EUEN, "mid"), SERVED(USEN, "mods/mid/" USEN, "mid");
    SERVED(COMMON, "patch/one/" COMMON, "low"), SERVED("x/D.byml", "patch/two/x/D.byml", "low");
    SERVED("Pack/A.pack.zs", "list/Pack/A.pack.zs", "romfs_mods");
    SERVED("TexToGo/T.txtg", "install/romfs-patches/TexToGo/T.txtg", "the port's patches"), SERVED("Port/p.bin", "install/romfs-patches/Port/p.bin", "the port's patches");
    CHECK(overlays.n == 10, "%zu files served", overlays.n);
    for (size_t k = 0; k < overlays.n; k++) CHECK(overlays.at[k].listed == (overlays.at[k].from == FROM_MOD), "%s", overlays.at[k].name);
#define COUNTS(m, r, a, o, g) CHECK(m->replaced == r && m->added == a && m->overridden == o && m->merged == g, "%s: %u %u %u %u", m->name, m->replaced, m->added, m->overridden, m->merged)
    COUNTS(top, 1, 2, 0, 0), COUNTS(mid, 1, 0, 2, 1), COUNTS(low, 2, 0, 2, 1);
    CHECK(top->other_version == 1 && one->served == 1 && one->lost == 1 && two->served == 1 && !two->lost, "%u, %u %u, %u %u", top->other_version, one->served, one->lost, two->served, two->lost);
    CHECK(conflict[0][1] == 2 && conflict[1][2] == 2 && !conflict[0][2] && !conflict[2][1], "conflicts %u %u", conflict[0][1], conflict[1][2]);
    CHECK(strstr(t_log, "patches two and one both change x/D.byml; two's is used"), "%s", t_log);
}

static void s_portuguese(void) {
    setting("ptbr", in(here, "pt/text")), puts_in(here, "pt/text", "pt");
    FOLDER("romfs-patches", T(EUEN, "port"));
    rom_patches_load();
    SERVED(EUEN, "pt/text", "romfs_mods");
}
static void s_portuguese_list(void) {   // the player's own folder has the text too
    setting("ptbr", in(here, "pt/text")), puts_in(here, "pt/text", "pt");
    setting("TOTK_ROMFS_MODS", in(here, "zlist")), folder(in(here, "zlist"), (Item[]){T(EUEN, "list")}, 1, "", "");
    rom_patches_load();
    SERVED(EUEN, "zlist/" EUEN, "romfs_mods");
}

static void s_texpacks(void) {   // a texture belongs to one mod with all its parts
    ModInfo *pack = add_mod("pack"), *second = add_mod("second"), *plain = add_mod("plain"), *other = add_mod("other");
    pack->texture_grow_kib = second->texture_grow_kib = 1;
    puts_in(pack->romfs, "TexToGo/T.txtg", "4k"), puts_in(pack->romfs, "TexToGo/U.txtg", "4k"), puts_in(pack->romfs, "TexToGo/V.txtg", "4k"), puts_in(pack->romfs, "TexToGo/V.x.txtg", "4k"), puts_in(pack->romfs, "Font/F.bfarc.zs", "4k");
    puts_in(second->romfs, "TexToGo/U.0.txtg", "2k"), puts_in(second->romfs, "TexToGo/W.1.txtg", "2k");
    puts_in(plain->romfs, "TexToGo/t.3.txtg", "own"), puts_in(plain->romfs, "TexToGo/V.y.txtg", "own"), puts_in(other->romfs, "TexToGo/T.4.txtg", "own"), puts_in(plain->romfs, "Font/F.bfarc.zs", "own");
    rom_patches_load();
    NOT_SERVED("TexToGo/T.txtg"), NOT_SERVED("TexToGo/U.0.txtg");
    SERVED("TexToGo/U.txtg", "mods/pack/TexToGo/U.txtg", "pack"), SERVED("TexToGo/V.txtg", "mods/pack/TexToGo/V.txtg", "pack"), SERVED("TexToGo/V.x.txtg", "mods/pack/TexToGo/V.x.txtg", "pack");
    SERVED("TexToGo/T.4.txtg", "mods/other/TexToGo/T.4.txtg", "other"), SERVED("TexToGo/t.3.txtg", "mods/plain/TexToGo/t.3.txtg", "plain");
    SERVED("TexToGo/W.1.txtg", "mods/second/TexToGo/W.1.txtg", "second"), SERVED("Font/F.bfarc.zs", "mods/plain/Font/F.bfarc.zs", "plain");
    CHECK(pack->overridden == 2 && second->overridden == 1 && conflict[2][0] == 2 && conflict[0][1] == 1, "%u %u %u %u", pack->overridden, second->overridden, conflict[2][0], conflict[0][1]);
}

static void s_settings(void) {   // rows a setting leaves out
    folder(in(install, "romfs-patches"), (Item[]){T(USEN, "off")}, 1, "fast_quick_menu", "");
    rom_patches_load();
    NOT_SERVED(USEN);
    CHECK(!romfs_patches_loaded(), "a folder of which nothing is served");
}

static const char *bad;
static void s_bad(void) {   // the port's folder is wrong: the game stops
    folder(in(install, "romfs-patches"), (Item[]){T(!strcmp(bad, "new") ? "No/such" : USEN, "port")}, 1, "", bad);
    if (!strcmp(bad, "new")) folder(in(install, "romfs-patches"), (Item[]){T("No/such", "port")}, 1, "", "original");
    rom_patches_load();
}
static void s_prompts_bad(void) {   // the prompts' folder is wrong: the plain one serves
    prompts_pick = PROMPTS_XBOX;
    FOLDER("romfs-patches", T(COMMON, "port"));
    folder(in(install, "romfs-patches-xbox"), (Item[]){T(COMMON, "xbox"), T(USEN, "xbox")}, 2, "", bad);
    rom_patches_load();
    SERVED(COMMON, "install/romfs-patches/" COMMON, "the port's patches"), NOT_SERVED(USEN);
    CHECK(!romfs_prompts() && romfs_prompts_off("romfs-patches-xbox") == ROMFS_PROMPTS_FAILED && romfs_prompts_ready("romfs-patches-xbox"), "%d", romfs_prompts_off("romfs-patches-xbox"));
}

static void s_prompts(void) {
    prompts_pick = PROMPTS_XBOX;
    tools();
    FOLDER("romfs-patches", T(EUEN, "port")), FOLDER("romfs-patches-xbox", T(COMMON, "xbox"));
    rom_patches_load();
    SERVED(COMMON, "install/romfs-patches-xbox/" COMMON, "the port's patches"), NOT_SERVED(EUEN);
    CHECK(romfs_prompts() && !strcmp(romfs_prompts(), "romfs-patches-xbox") && !romfs_prompts_off("romfs-patches-xbox") && romfs_patches_loaded() && !nran, "%d commands", nran);
    CHECK(!romfs_prompts_ready("romfs-patches-pc") && !romfs_prompts_off("romfs-patches-pc"), "folders not asked for");
}

static void s_prompts_missing(void) {
    prompts_pick = PROMPTS_PC;
    tools();
    FOLDER("romfs-patches", T(EUEN, "port"));
    rom_patches_load();
    SERVED(EUEN, "install/romfs-patches/" EUEN, "the port's patches");
    CHECK(romfs_prompts_off("romfs-patches-pc") == ROMFS_PROMPTS_MISSING && nran == 1 && !romfs_prompts_off("romfs-patches-xbox"), "%d", nran);
    RAN(0, HEAD "./install/romfs-patches-pc --background --prompts pc --binds ./install/totk.ini ");
}

static void s_own_folder(void) {   // TOTK_ROMFS_PATCHES
    prompts_pick = PROMPTS_XBOX;
    tools();
    setting("TOTK_ROMFS_PATCHES", in(here, "mine"));
    folder(in(here, "mine"), (Item[]){T(EUEN, "mine")}, 1, "", "");
    FOLDER("romfs-patches", T(USEN, "port")), FOLDER("romfs-patches-xbox", T(COMMON, "xbox"));
    rom_patches_load();
    SERVED(EUEN, "mine/" EUEN, "the port's patches"), NOT_SERVED(USEN), NOT_SERVED(COMMON);
    CHECK(romfs_prompts_off("romfs-patches-xbox") == ROMFS_PROMPTS_PATCHES && !nran, "%d", nran);
}
static void s_none(void) {
    setting("TOTK_ROMFS_PATCHES", "0");
    FOLDER("romfs-patches", T(USEN, "port"));
    rom_patches_load();
    CHECK(!overlays.n && !romfs_patches_loaded() && !strstr(t_log, "manifest"), "%s%s", served(), t_log);
}

static void s_wide(void) {   // another shape: the folder of that size or shape, and the prompts'
    out_w = 5120, out_h = 2160, prompts_pick = PROMPTS_PLAYSTATION;
    tools();
    setting("TOTK_HUD_WIDTH", "16:9");
    FOLDER("romfs-patches", T(EUEN, "16x9")), FOLDER("romfs-patches-2560x1080", T(EUEN, "wide"));
    rom_patches_load();
    SERVED(EUEN, "install/romfs-patches-2560x1080/" EUEN, "the port's patches");
    CHECK(romfs_prompts_off("romfs-patches-playstation") == ROMFS_PROMPTS_SHAPE && nran == 3, "%d", nran);
    RAN(0, HEAD "./install/romfs-patches-playstation --background --prompts playstation ");
    RAN(1, HEAD "./install/romfs-patches-2560x1080-hud16x9 --background --aspect 2560x1080 --hud 16:9 ");
    RAN(2, HEAD "./install/romfs-patches-playstation-2560x1080-hud16x9 --background --aspect 2560x1080 --hud 16:9 --prompts playstation ");
}
static void s_wide_prompts(void) {
    out_w = 5120, out_h = 2160, prompts_pick = PROMPTS_XBOX;
    FOLDER("romfs-patches-2560x1080", T(EUEN, "wide")), FOLDER("romfs-patches-xbox-2560x1080", T(USEN, "xbox"));
    rom_patches_load();
    SERVED(USEN, "install/romfs-patches-xbox-2560x1080/" USEN, "the port's patches"), NOT_SERVED(EUEN);
    CHECK(romfs_prompts() && !strcmp(romfs_prompts(), "romfs-patches-xbox"), "the prompts go by their plain name");
}

// The port's changes on a mod's files: asked for at the first start, served at the second.
static void made(const char *dir, const Item *f, const Item *from, int n) {
    char m[4000], *p = m, sha[65], original[65];
    for (int i = 0; i < n; i++) {
        put(dir, f[i].name, f[i].data, f[i].size), hex_of(f[i].data, f[i].size, sha), hex_of(from[i].data, from[i].size, original);
        p += sprintf(p, "%s\t%zu\t%s\t%s\n", f[i].name, f[i].size, sha, original);
    }
    puts_in(dir, "manifest.tsv", m);
}
static void s_layout(void) {
    char sha[65], dir[1300], command[2000];
    ModInfo *m = add_mod("mod");
    out_w = 5120, out_h = 1440, setting("TOTK_HUD_WIDTH", "21:9");
    tools();
    FOLDER("romfs-patches-3840x1080-hud21x9", T(COMMON, "port")), puts_in(m->romfs, COMMON, "mod");
    hex_of("mod", 3, sha), snprintf(dir, sizeof dir, "profile/layout/3840x1080-hud21x9/%.16s", sha);
    if (turn == 2) made(in(here, dir), (Item[]){T(COMMON, "both")}, (Item[]){T(COMMON, "mod")}, 1);
    if (turn == 3) puts_in(in(here, dir), COMMON, "torn");
    if (turn == 4) made(in(here, dir), (Item[]){T(COMMON, "both")}, (Item[]){T(COMMON, "another")}, 1);
    if (turn == 5) setting("TOTK_MOD_LAYOUT", "0");
    rom_patches_load();
    char want[1500];
    snprintf(want, sizeof want, COMMON " <- %s%s" COMMON " (mod)", turn == 2 ? dir : "mods/mod", "/");
    CHECK(strstr(served(), want), "turn %d: %s", turn, listed);
    snprintf(command, sizeof command, HEAD "./%s --background --archive ./mods/mod/" COMMON " --aspect 3840x1080 --hud 21:9 ", dir);
    CHECK(nran == (turn != 2 && turn != 5) && (!nran || !strcmp(ran[0].line, command)), "turn %d: %s", turn, ran[0].line);
    CHECK(m->replaced == 1 && plat_dir_exists(in(here, "profile/layout/3840x1080-hud21x9")), "the folder for the tool");
}
static void s_layout_16x9(void) {   // no tools: it stays as the mod has it
    ModInfo *m = add_mod("mod");
    FOLDER("romfs-patches", T(COMMON, "port")), puts_in(m->romfs, COMMON, "mod");
    rom_patches_load();
    SERVED(COMMON, "mods/mod/" COMMON, "mod");
    CHECK(strstr(t_log, "no setup tools next to the game to add the port's edits"), "%s", t_log);
}

static void s_prompts_mod(void) {
    char sha[2][65], all[2 * 200], key[65], dir[1300], command[2400];
    ModInfo *m = add_mod("mod");
    prompts_pick = PROMPTS_XBOX;
    tools();
    FOLDER("romfs-patches", T(COMMON, "port")), FOLDER("romfs-patches-xbox", T(COMMON, "xbox"), T(USEN, "xbox"), T("Font/F.bfarc.zs", "xbox"), T(TABLE, "xbox"));
    puts_in(m->romfs, COMMON, "mod"), puts_in(m->romfs, USEN, "mod"), puts_in(m->romfs, TABLE, "mod");
    puts_in(add_mod("low")->romfs, USEN, "low");
    hex_of("mod", 3, sha[0]), hex_of("mod", 3, sha[1]);
    char *p = all;
    const char *const part[] = {COMMON, sha[0], USEN, sha[1]};
    for (int i = 0; i < 4; i++) strcpy(p, part[i]), p += strlen(p) + 1;
    hex_of(all, (size_t)(p - all), key), snprintf(dir, sizeof dir, "profile/prompts-mods/romfs-patches-xbox/%.16s", key);
    if (turn == 2) made(in(here, dir), (Item[]){T(COMMON, "both"), T(USEN, "both")}, (Item[]){T(COMMON, "mod"), T(USEN, "mod")}, 2);
    if (turn == 3) puts_in(in(here, dir), USEN, "torn");
    rom_patches_load();
    char want[1500];
    snprintf(want, sizeof want, USEN " <- %s/" USEN " (mod)", turn == 2 ? dir : "mods/mod");
    CHECK(strstr(served(), want), "turn %d: %s", turn, listed);
    if (turn == 2) {
        SERVED("Font/F.bfarc.zs", "install/romfs-patches-xbox/Font/F.bfarc.zs", "the port's patches");
        CHECK(romfs_prompts() && !romfs_prompts_off("romfs-patches-xbox") && !nran, "%d commands", nran);
        return;
    }
    NOT_SERVED("Font/F.bfarc.zs");
    CHECK(!romfs_prompts() && romfs_prompts_off("romfs-patches-xbox") == ROMFS_PROMPTS_MODS_MAKING && romfs_patches_loaded(), "off %d", romfs_prompts_off("romfs-patches-xbox"));
    snprintf(command, sizeof command, HEAD "./%s --background --prompts xbox --reuse ./install/romfs-patches-xbox --archive ./mods/mod/" COMMON " --mals ./mods/mod/" USEN " ", dir);
    RAN(0, command);
}
static void s_prompts_font(void) {   // a mod with one of the fonts
    ModInfo *m = add_mod("mod");
    prompts_pick = PROMPTS_XBOX;
    tools();
    FOLDER("romfs-patches", T(COMMON, "port")), FOLDER("romfs-patches-xbox", T(COMMON, "xbox"), T("Font/F.bfarc.zs", "xbox"));
    puts_in(m->romfs, "Font/F.bfarc.zs", "mod");
    rom_patches_load();
    SERVED("Font/F.bfarc.zs", "mods/mod/Font/F.bfarc.zs", "mod"), SERVED(COMMON, "install/romfs-patches/" COMMON, "the port's patches");
    CHECK(romfs_prompts_off("romfs-patches-xbox") == ROMFS_PROMPTS_MODS && !nran, "off %d", romfs_prompts_off("romfs-patches-xbox"));
}

// ---- the size table
static void sized_mods(ModInfo **a, ModInfo **b) {
    *a = add_mod("a"), *b = add_mod("b");
    size_t n;
    void *z = pack_of(large, sizeof large, &n);
    put((*a)->romfs, "Pack/A.pack.zs", z, n);
    z = frame(large, sizeof large, 0, &n);
    put((*a)->romfs, "Font/F.bfarc.zs", z, n), puts_in((*a)->romfs, "Added/new.bgyml", "0123456789");
    put((*a)->romfs, "x/D.byml", large, sizeof large);
    z = table((Entry[]){{"Other/O.bin", 777}, {"Data/D.byml", 3999}, {"In/M.bgyml", 2001}}, 3, &n);
    put((*b)->romfs, TABLE, z, n);
    z = table((Entry[]){{"Other/P.bin", 888}, {"Own/q.bin", 999999}, {"Added/new.bgyml", 888888}}, 3, &n);
    put((*b)->romfs, OLD_TABLE, z, n), puts_in((*b)->romfs, "Own/q.bin", turn < 4 ? "q" : "changed");
}
static void s_sizes(void) {
    ModInfo *a, *b;
    sized_mods(&a, &b);
    if (turn == 6) plat_file_write(in(here, "profile/mods/ResourceSizeTable.Product.121.rsizetable.zs"), "torn", 4);
    if (turn == 7) setting("TOTK_RESTBL_CACHE", "0");
    setting("learned", "1");
    rom_patches_load();
    CHECK(b->other_version == 1, "%u for another version", b->other_version);
    rom_sizes_build();
    SERVED(TABLE, "profile/mods/ResourceSizeTable.Product.121.rsizetable.zs", "b"), NOT_SERVED(OLD_TABLE);
    int kept = strstr(t_log, "its merged table is used") != NULL;
    CHECK(kept == (turn == 2 || turn == 3 || turn == 5), "turn %d: %s", turn, t_log);
    char key[80];
    CHECK(entry("Other/O.bin") == 777 && entry("Data/D.byml") == 4000 && entry("Own/q.bin") == 999999 && !entry("Other/P.bin"), "merged: %u %u %u %u",
          entry("Other/O.bin"), entry("Data/D.byml"), entry("Own/q.bin"), entry("Other/P.bin"));
    uint32_t grew = restbl_grow("Font/F.bfarc", 1000, 4, sizeof large, 0), member = restbl_grow("In/M.bgyml", 2000, sizeof small, sizeof large, 0);
    uint32_t learned = (grew + 3 * (grew / 2 + 16384) + 31) & ~31u;
    CHECK(entry("Font/F.bfarc") == learned && entry("In/M.bgyml") == member && member > 2001, "grown: %u of %u, %u of %u", entry("Font/F.bfarc"), learned, entry("In/M.bgyml"), member);
    CHECK(entry(restbl_key("Added/new.bgyml", key, sizeof key)) == restbl_estimate(key, 10) && entry("no/entry") == 3 * 65536 && !entry("x/D.byml"), "added: %u, %u", entry(key), entry("no/entry"));
}
static void s_sizes_fit(void) {
    ModInfo *m = add_mod("a");
    puts_in(m->romfs, "Font/F.bfarc.zs", "f");
    rom_patches_load(), rom_sizes_build();
    NOT_SERVED(TABLE);
    CHECK(strstr(t_log, turn == 1 ? "fit the game's entries (" : "the ones of the last start: they fit"), "turn %d: %s", turn, t_log);
}
static void s_sizes_made(void) {   // a file of the port counts only when it is marked as grown
    puts_in(here, "w", "w");
    PlatFileId id;
    FOLDER("romfs-patches", {"Font/F.bfarc.zs", large, sizeof large});
    rom_patches_load(), rom_sizes_build();
    NOT_SERVED(TABLE);
    size_t n;
    void *z = pack_of(large, sizeof large, &n);
    CHECK(rom_stamp(in(here, "w"), &id) && !rom_stamp(in(here, "none"), &id), "stamps");
    Overlay *o = rom_make("Pack/A.pack.zs", z, n, "sub", "what", "keeps");
    CHECK(o && !strcmp(o->name, "Pack/A.pack.zs") && o->mod < 0 && o->from == FROM_PORT, "a made file");
    o->sized = 1;
    rom_sizes_build();
    CHECK(entry("In/M.bgyml") > 2000 && entry("Font/F.bfarc") == 1000, "%u %u", entry("In/M.bgyml"), entry("Font/F.bfarc"));
}
static void s_own_table(void) {   // a mod's table that asks for nothing does not serve either
    size_t n;
    void *z = table((Entry[]){{"In/M.bgyml", 1}}, 1, &n);
    put(add_mod("a")->romfs, TABLE, z, n);
    rom_patches_load(), rom_sizes_build();
    CHECK(entry("In/M.bgyml") == 2000 && entry("Data/D.byml") == 4000, "%u %u", entry("In/M.bgyml"), entry("Data/D.byml"));
}

// ---- the files' own part
static void add_one(size_t k, void *ctx) { __atomic_fetch_add(&((int *)ctx)[k], 1, __ATOMIC_RELAXED); }
static void s_files(void) {
    size_t n, zn;
    const Item *a = game_file("Pack/A.pack.zs");
    uint8_t *raw = rom_unpack(a->data, a->size, &n);
    CHECK(raw && n > sizeof small && rom_dictionaries() == 2, "%d dictionaries", rom_dictionaries());
    for (int with = 0; with < 2; with++) {
        void *z = rom_pack(raw, n, with ? "bcett.byml.zsdic" : NULL, &zn);
        size_t back_n = 0;
        uint8_t *back = z ? rom_unpack(z, zn, &back_n) : NULL;
        CHECK(back && back_n == n && !memcmp(raw, back, n) && ZSTD_getDictID_fromFrame(z, zn) == (with ? 78u : 0u), "packed and unpacked");
        CHECK(z && !rom_unpack(z, zn - 1, &back_n) && !back_n, "a frame cut short");
    }
    CHECK(!rom_pack(raw, n, "none.zsdic", &zn) && !zn && !rom_unpack("junk", 4, &zn), "a dictionary that is not there");
    static int count[3000];
    rom_each(3000, add_one, count, "test");
    for (int i = 0; i < 3000; i++) CHECK(count[i] == 1, "item %d done %d times", i, count[i]);
    // a made file: the same bytes keep the file
    PlatFileId one, two;
    CHECK(rom_make("x/D.byml", strdup("made"), 4, "s/t", NULL, "-") && rom_stamp(in(here, "profile/s/t/D.byml"), &one), "a made file");
    plat_sleep_ns(30000000);
    CHECK(rom_make("x/D.byml", strdup("made"), 4, "s/t", NULL, "-") && rom_stamp(in(here, "profile/s/t/D.byml"), &two) && rom_same(&one, &two), "written again");
    CHECK(rom_make("x/D.byml", strdup("more"), 4, "s/t", NULL, "-") && rom_stamp(in(here, "profile/s/t/D.byml"), &two) && !rom_same(&one, &two), "a change is not told");
    char *p = rom_served("x/D.byml", &n, "-"), *q = rom_original(rom_find(&rom, "x/D.byml"), &zn);
    CHECK(n == 4 && !memcmp(p, "more", 4) && zn == 1 && *q == 'd', "the made file and the game's");
    CHECK(overlays.n == 1, "%zu files", overlays.n);
    puts_in(profile, "new", "added");
    rom_stamp(in(profile, "new"), &one);
    overlay_add(&overlays, &(Overlay){.file = ROM_NONE, .name = "a/new", .path = in(profile, "new"), .id = one, .mod = -1});
    for (int numbered = 0; numbered < 2; numbered++) {
        p = rom_served("a/new", &n, "-");
        CHECK(p && n == 5 && !memcmp(p, "added", 5), "an added file, numbered %d", numbered);
        overlay_number(&overlays, &rom);
    }
    puts_in(profile, "file", "x");
    CHECK(!rom_make("x/D.byml", strdup("z"), 1, "file", NULL, "-") && overlays.n == 2, "a folder that cannot be made");
    // checksums
    char hex[65], want[65];
    hex_of("more", 4, want);
    CHECK(rom_file_sha(in(here, "profile/s/t/D.byml"), hex) && !strcmp(hex, want) && !rom_file_sha(in(here, "none"), hex) && !*hex, "%s", hex);
    hex_of("euen", 4, want);
    RomFile f = rom_file(&rom, rom_find(&rom, EUEN));
    CHECK(rom_image_sha(f.offset, 4, hex) && !strcmp(hex, want) && !rom_image_sha(f.offset, 1u << 30, hex), "%s", hex);
    CHECK(!rom_image_read(hex, 65, image_n - 10) && rom_image_read(hex, 4, f.offset) && !memcmp(hex, "euen", 4), "reads of the image");
}

static void s_bad_image(void) { rom_image_open(in(here, "romfs.bin"), image_n + 1); }
static void s_verify(void) {   // the whole image's checksum: 1 full, 2 again, 3 another file, 4 force, 5 wrong
    char hex[65];
    hex_of(image, image_n, hex);
    if (turn == 1) rom_image_verify(hex, here), CHECK(!*t_log || !strstr(t_log, "SHA-256 ok"), "not asked for");
    setting("TOTK_ROMFS_VERIFY", turn >= 4 ? "force" : "full");
    if (turn == 5) *hex ^= 1;
    rom_image_verify(hex, here);
    CHECK((strstr(t_log, "unchanged since") != NULL) == (turn == 2), "turn %d: %s", turn, t_log);
}

static void s_listing(void) {   // the mark after a wrong listing
    ModInfo *m = add_mod("a");
    puts_in(m->romfs, USEN, "x");
    if (turn == 1) puts_in(install, "build-cache/x", ""), rom_mods_listing_wrong("p");
    rom_patches_load();
    CHECK(overlays.n == 1 && !overlays.at[0].listed && overlays.at[0].id.size == 1, "the file was not opened");
}

static void s_folders(void) {   // what the menu asks
    char name[ROM_NAME];
    RomMaker m;
    puts_in(install, "build-cache/rebuild.txt", "py.exe\n-c\nx\nkit\n"), puts_in(install, "py.exe", ""), puts_in(install, "romfs/romfs.bin", "");
    CHECK(!rom_maker(&m, "o"), "without its script");
    puts_in(install, "kit/tools/make_romfs_patches.py", ""), CHECK(rom_maker(&m, "o"), "with it");
    plat_file_delete(in(install, "romfs/romfs.bin")), CHECK(!rom_maker(&m, "o"), "without the game's files");
    CHECK(!romfs_folders_can_prepare() && !romfs_folders_prepare(1920, 1080, "romfs-patches-pc"), "without the tools");
    puts_in(install, "romfs-patches-5120x2160/manifest.tsv", ""), puts_in(install, "romfs-patches-2560x1080-hud16x9/manifest.tsv", "");
    puts_in(install, "romfs-patches-xbox-5120x2160-hud16x9/manifest.tsv", ""), puts_in(install, "romfs-patches-xbox-2560x1080-hud16x9/manifest.tsv", "");
    puts_in(install, "romfs-patches-3840x1080/manifest.tsv", "");
    setting("TOTK_HUD_WIDTH", "16:9");
    CHECK(rom_shaped("romfs-patches", 5120, 2160, 1, name) && !strcmp(name, "romfs-patches-2560x1080-hud16x9"), "the HUD's width before the exact size: %s", name);
    CHECK(rom_shaped("romfs-patches-xbox", 5120, 2160, 0, name) && !strcmp(name, "romfs-patches-xbox-5120x2160-hud16x9"), "the exact size first: %s", name);
    setting("TOTK_HUD_WIDTH", "21:9");
    CHECK(rom_shaped("romfs-patches", 5120, 1440, 1, name) && !strcmp(name, "romfs-patches-3840x1080"), "the full HUD will do: %s", name);
    CHECK(!rom_shaped("romfs-patches", 5120, 1440, 0, name) && !strcmp(name, "romfs-patches-3840x1080-hud21x9"), "or not: %s", name);
    CHECK(!*rom_hud_suffix(2400, 1080) && *rom_hud_suffix(2560, 1080) && !*rom_hud_suffix(1280, 800) && !strcmp(rom_hud_suffix(5120, 1440), "-hud21x9"), "a HUD no narrower than the screen");
    CHECK(!*rom_hud_suffix(3440, 1440), "it goes by the shape, not by the pixels");
    CHECK(romfs_shaped_ready(5120, 1440) && !romfs_shaped_ready(1280, 800) && romfs_shaped_prompts_ready("romfs-patches-xbox", 5120, 2160) == 0, "ready");
    CHECK(romfs_folders_missing(5120, 1440, NULL) == ROMFS_NEED_LAYOUT && !romfs_folders_missing(1920, 1080, NULL) && romfs_folders_missing(1920, 1080, "romfs-patches-pc") == ROMFS_NEED_PROMPTS, "missing");
    CHECK(romfs_folders_missing(5120, 1440, "romfs-patches-pc") == (ROMFS_NEED_PROMPTS | ROMFS_NEED_LAYOUT | ROMFS_NEED_SHAPED_PROMPTS), "all missing");
    setting("TOTK_ROMFS_PATCHES", "0");
    CHECK(!romfs_folders_missing(5120, 1440, "romfs-patches-pc"), "with a folder of the player's own nothing is");
}
static void s_prepare(void) {
    tools();
    puts_in(install, "romfs-patches-pc/manifest.tsv", "");
    setting("TOTK_HUD_WIDTH", "16:9");
    CHECK(romfs_folders_can_prepare() && !romfs_folders_prepare(1920, 1080, "romfs-patches-pc") && !nran, "nothing is missing");
    CHECK(romfs_folders_prepare(5120, 2160, "romfs-patches-pc") && nran == 2, "%d", nran);
    RAN(0, HEAD "./install/romfs-patches-2560x1080-hud16x9 --background --aspect 2560x1080 --hud 16:9 ");
    RAN(1, HEAD "./install/romfs-patches-pc-2560x1080-hud16x9 --background --aspect 2560x1080 --hud 16:9 --prompts pc --binds ./install/totk.ini --reuse ./install/romfs-patches-pc ");
    CHECK(romfs_folders_prepare(5120, 2160, "romfs-patches-pc") && nran == 2, "started twice");
    spawn_fails = 1;
    CHECK(!romfs_folders_prepare(1280, 800, NULL), "one that does not start");
    spawn_fails = 0;
    CHECK(romfs_folders_prepare(1280, 800, NULL) && nran == 3, "is tried again");
    RAN(2, HEAD "./install/romfs-patches-1280x800 --background --aspect 1280x800 --hud full ");
    for (int i = 0; i < 20; i++) {   // however many were started, each is remembered
        char key[20];
        RomMaker m;
        CHECK(rom_maker(&m, "o"), "the tool"), sprintf(key, "key %d", i);
        int before = nran;
        CHECK(rom_maker_start(&m, key) && nran == before + 1 && rom_maker_start(&m, key) && nran == before + 1, "key %d", i);
    }
}
static void s_appimage(void) {   // Linux: the AppImage runs its own tool
    char text[1400];
    snprintf(text, sizeof text, "%s\n--rebuild", in(here, "app"));
    puts_in(here, "app", ""), puts_in(install, "build-cache/rebuild.txt", text), puts_in(install, "romfs/romfs.bin", "");
    CHECK(romfs_folders_prepare(1920, 1080, "romfs-patches-xbox"), "the AppImage");
    RAN(0, "./app --make-romfs-patches --version v121 --romfs ./install/romfs --out ./install/romfs-patches-xbox --background --prompts xbox ");
}

// ---- one start: its name, how often it runs on the same folders, and whether it stops the game
static const struct { const char *name; void (*fn)(void); int turns, stops; } start[] = {
    {"plain", s_plain, 1}, {"mods", s_mods, 1}, {"portuguese", s_portuguese, 1}, {"portugueselist", s_portuguese_list, 1}, {"texpacks", s_texpacks, 1}, {"settings", s_settings, 1},
    {"bad:sha", s_bad, 1, 1}, {"bad:size", s_bad, 1, 1}, {"bad:original", s_bad, 1, 1}, {"bad:dash", s_bad, 1, 1}, {"bad:line", s_bad, 1, 1},
    {"bad:missing", s_bad, 1, 1}, {"bad:new", s_bad, 1, 1}, {"badprompts:sha", s_prompts_bad, 1}, {"badprompts:line", s_prompts_bad, 1}, {"prompts", s_prompts, 1},
    {"missing", s_prompts_missing, 1}, {"own", s_own_folder, 1}, {"none", s_none, 1}, {"wide", s_wide, 1}, {"wideprompts", s_wide_prompts, 1},
    {"layout", s_layout, 5}, {"layout16x9", s_layout_16x9, 1}, {"promptsmod", s_prompts_mod, 3}, {"promptsfont", s_prompts_font, 1},
    {"sizes", s_sizes, 7}, {"fit", s_sizes_fit, 2}, {"madesizes", s_sizes_made, 1}, {"owntable", s_own_table, 1}, {"badimage", s_bad_image, 1, 1}, {"files", s_files, 1}, {"verify", s_verify, 4}, {"verifybad", s_verify, 5, 5},
    {"listing", s_listing, 2}, {"folders", s_folders, 1}, {"prepare", s_prepare, 1}, {"appimage", s_appimage, 1},
};
enum { STARTS = sizeof start / sizeof *start };

static void run_start(int k, int t) {
    static char index[1200];
    char *end = plat_last_sep(here);
    snprintf(end ? end + 1 : here, 40, "start%d", k);
    for (char *c = here; *c; c++) if (*c == '\\') *c = '/';
    snprintf(profile, sizeof profile, "%s/profile", here), snprintf(install, sizeof install, "%s/install", here);
    snprintf(index, sizeof index, "%s/romfs-index.bin", install), setting("TOTK_ROMFS_INDEX", index), setting("TOTK_PAD_LAYOUT", "nintendo");
    plat_file_mkdir_p(profile), plat_file_mkdir_p(install);
    turn = t, bad = strchr(start[k].name, ':') ? strchr(start[k].name, ':') + 1 : "";
    start_name = start[k].name;
    make_game();
    start[k].fn();
}

static char exe[1000];
static int failed[STARTS], next_start;
static void run_starts(void *arg) {
    (void)arg;
    for (int k; (k = __atomic_fetch_add(&next_start, 1, __ATOMIC_RELAXED)) < STARTS;)
        for (int t = 1; t <= start[k].turns; t++) {
            char line[1100];
#ifdef _WIN32
            snprintf(line, sizeof line, "\"\"%s\" %d %d\"", exe, k, t);
            int code = system(line);
#else
            snprintf(line, sizeof line, "\"%s\" %d %d", exe, k, t);
            int code = system(line) >> 8;
#endif
            if (code != (t == start[k].stops ? 9 : 0)) failed[k] = t * 1000 + code;
        }
}

int main(int argc, char **argv) {
    CHECK(plat_exe_path(here, sizeof here), "the test's folder");
    if (argc > 2) {
        int k = atoi(argv[1]);
        run_start(k, atoi(argv[2]));
        if (t_fails) printf("in %s, turn %s\n", start[k].name, argv[2]);
        return t_fails != 0;
    }
    strcpy(exe, here);
    PlatThread *t[8];
    for (int i = 0; i < 8; i++) t[i] = plat_thread_new(run_starts, NULL, "starts");
    for (int i = 0; i < 8; i++) if (t[i]) plat_thread_join(t[i]);
    for (int k = 0; k < STARTS; k++) CHECK(!failed[k], "%s: turn %d ended with %d", start[k].name, failed[k] / 1000, failed[k] % 1000);
    return t_result("the start of the RomFS");
}
