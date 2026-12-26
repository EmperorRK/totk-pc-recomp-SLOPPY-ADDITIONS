// runtime/resolution.c, heap_growth.c and heap_table.c without the game: what common settings make of the sizes, the heap
// growth, the table and the patch page; the heap budget; a table of our own making, damaged in every way a byte can be.
// clang -std=gnu11 -Iruntime tests/resolution_test.c runtime/resolution.c runtime/heap_growth.c runtime/heap_table.c -lzstd
// Every case runs in a child of its own (the code settles once per start): the program calls itself with the case's name.
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zstd.h>

#include "cfg.h"
#include "coop_core.h"
#include "heap_guard.h"
#include "host.h"
#include "mods.h"
#include "ov.h"
#include "platform/platform.h"
#include "resolution_own.h"
#include "ui_text.h"

static int failed;
#define CHECK(c) ((c) ? (void)0 : (void)(failed = 1, printf("line %d: %s\n", __LINE__, #c)))

// ---- the settings and the rest of the program
int version __asm__("rt_game_version") = 121;
volatile int g_fnprof;
static const char *settings[][2] = {{"OUTPUT_RES", "1920x1080"}, {"RENDER_SCALE", "game"}, {"SHADOW_RES", "game"}, {"DLSS", "dlaa"},
    {"GRASS_RANGE", "100"}, {"SHADOW_RANGE", "100"}, {"TEX_HEAP_EXTRA_MB", "0"}, {"FOV", "100"}, {"VERT_PLUS", "0"}, {"DYNAMIC_RES", "1"},
    {"ROMFS_PATCHES", NULL}, {"POOL64_PATCH", NULL}, {"TEXPLACE_PATCH", NULL}, {"TEXCLASS_PATCH", NULL}};
static const char **setting(const char *name) {
    for (size_t i = 0; i < sizeof settings / sizeof *settings; i++)
        if (!strcmp(settings[i][0], name + 5 * !strncmp(name, "TOTK_", 5))) return &settings[i][1];
    printf("no setting %s\n", name), exit(1);
}
const char *cfg_value(const char *name) { return *setting(name); }
const char *cfg_get(const char *name) { return *setting(name); }
int cfg_int(const char *name) { return atoi(*setting(name)); }
int cfg_bool(const char *name) { return strcmp(*setting(name), "0") != 0; }

static char last_log[1000];
static int logs;
void rt_log(const char *f, ...) { va_list a; va_start(a, f); vsnprintf(last_log, sizeof last_log, f, a); va_end(a); logs++; }
static int upscaler, handheld, plugins_known = 1, zgw = 1, shaped;
int vk_upscaler_engine(void) { return upscaler; }
int vk_upscaler_on(void) { return upscaler != 0; }
int ov_handheld(void) { return handheld; }
int plugins_heap_known(void) { return plugins_known; }
int plugins_has_zgw_heap(void) { return zgw; }
int romfs_shaped_ready(unsigned w, unsigned h) { return (void)w, (void)h, shaped; }
void menu_toast(int text, int ms) { (void)text, (void)ms; }
static uint64_t patches_kib;
uint64_t mods_patch_tex_kib(void) { return patches_kib; }
uint64_t coop_tex_heap_kib(uint64_t own, uint64_t shipped) { return (void)own, (void)shipped, 0; }
uint64_t coop_actor_heap_kib(uint64_t shipped) { return (void)shipped, 0; }
static int distance_mib;
uint64_t draw_distance_actor_heap_extra_kib(void) { return (uint64_t)distance_mib << 10; }
static ModHeapRoom rooms[1] = {{"RSDB", 8192}};
static int nrooms;
const ModHeapRoom *mod_heaps_rooms(int *n) { return *n = nrooms, rooms; }
uint64_t mod_heaps_extra_kib(void) { return nrooms ? 8192 : 0; }
uint64_t heap_guard_tex_kib(uint64_t want, uint64_t need, unsigned share, int *low) { return (void)need, (void)share, *low = 0, want; }
int plat_exe_path(char *out, size_t cap) { return snprintf(out, cap, "C:/game/totk.exe"), 1; }
int plat_file_exists(const char *path) { return !strcmp(path, "C:/game/nvngx_dlss.dll"); }
void plat_commit_info(double *a, double *b, double *c) { *a = *b = *c = 0; }
static uint8_t *pack; static size_t pack_n;
uint8_t *plat_file_read(const char *path, uint64_t *n) {
    if (!pack || strcmp(path, "pack/System/HeapSize/Product.Nin_NX_NVN.HeapDef.byml.zs")) return NULL;
    return *n = pack_n, memcpy(malloc(pack_n), pack, pack_n);
}
void mods_peek_romfs(void (*cb)(const char *, const char *, void *), void *ctx) { cb("empty", "empty", ctx), cb("A pack", "pack", ctx); }
static const char *const sets[] = {"output", "scene", "shadow", "cascade", "grass", "aspect", "mapview", "fov", "fixres", "texplace", "texclass", "pool64"};
static int on[12];
static uint8_t page[512] __attribute__((aligned(8)));
int rt_patch_set(const char *name) { for (int i = 0; i < 12; i++) if (!strcmp(sets[i], name)) return i; return -1; }
int rt_patch_enabled(int set) { return on[set]; }
void rt_patch_switch(int set, int value) { on[set] = value != 0; }
void rt_patch_disable(int set) { on[set] = 0; }
void *rt_patch_page(void) { return page; }
static int calls;
uint64_t rt_call(Cpu *c, uint64_t f, int n, ...) { CHECK(f == 0x7000585bd0 && n == 2); return calls++, c->x[3] = 99, 0; }
static float at(int place) { float f; return memcpy(&f, page + place, 4), f; }
static uint32_t word(int place) { uint32_t v; return memcpy(&v, page + place, 4), v; }

// ---- a table: root {Heaps: {name: {Size}}}, keys in one table
static const char *const names[] = {"Heaps", "Size", "DynamicTextureAllocatorMem", "Graphics", "TextureHeap",
    "\xe3\x82\xb2\xe3\x83\xbc\xe3\x83\xa0\xe3\x82\xb0\xe3\x83\xa9\xe3\x83\x95\xe3\x82\xa3\xe3\x83\x83\xe3\x82\xaf\xe3\x82\xb9", "\xe8\x8d\x89",
    "ActorInstanceHeap", "Actor", "RSDB"};
enum { NAMES = sizeof names / sizeof *names, HEAPS = NAMES - 2 };
static const uint32_t kib[HEAPS] = {113664, 201728, 506880, 568064, 9318, 385024, 450560, 40960};
static uint8_t raw[1024]; static size_t raw_n;
static void put(size_t place, uint32_t v) { memcpy(raw + place, &v, 4); }
static uint8_t *table(uint32_t texture, size_t *n) {
    size_t keys = 16, text = keys + 4 + 4 * (NAMES + 1);
    memset(raw, 0, sizeof raw), memcpy(raw, "YB\7", 3);
    put(4, 16), put(keys, 0xc2 | NAMES << 8);
    for (int i = 0; i < NAMES; i++) put(keys + 4 + 4 * i, (uint32_t)(text - keys)), strcpy((char *)raw + text, names[i]), text += strlen(names[i]) + 1;
    put(keys + 4 + 4 * NAMES, (uint32_t)(text - keys));
    size_t root = (text + 3) & ~3ull, heaps = root + 12, one = heaps + 4 + 8 * HEAPS;
    put(12, (uint32_t)root), put(root, 0xc1 | 1 << 8), put(root + 4, 0xc1u << 24), put(root + 8, (uint32_t)heaps), put(heaps, 0xc1 | HEAPS << 8);
    for (int i = 0; i < HEAPS; i++, one += 12) {
        put(heaps + 4 + 8 * i, (uint32_t)(i + 2) | 0xc1u << 24), put(heaps + 8 + 8 * i, (uint32_t)one);
        put(one, 0xc1 | 1 << 8), put(one + 4, 1 | 0xd1u << 24), put(one + 8, i == 2 ? texture : kib[i]);
    }
    raw_n = one;
    uint8_t *z = malloc(2048);
    return *n = ZSTD_compress(z, 2048, raw, raw_n, 3), z;
}
static uint32_t served[HEAPS];
static int built, actor_grown;
void fs_init(void) {   // romfs.c
    size_t n, m = 0; uint8_t *z = table(kib[2], &n); void *o = NULL;
    built = res_heapdef_build(z, n, &o, &m, &actor_grown);
    HeapTable t;
    if (built && heap_table_open(&t, o, m, "")) {
        for (int i = 0; i < HEAPS; i++) served[i] = (uint32_t)*heap_table_size(&t, names[i + 2]) - kib[i];
        heap_table_close(&t), res_heapdef_served();
    }
    free(z), free(o);
}
static void set(const char *name, const char *value) { *setting(name) = value; }
static int sizes(unsigned a, unsigned b, unsigned c, unsigned d) { unsigned o[2], s[2]; return res_sizes(o, s), o[0] == a && o[1] == b && s[0] == c && s[1] == d; }

// ---- the cases
static void shipped(void) {
    CHECK(!res_heap_extra_bytes() && !res_tex_heap_pool_bytes() && !res_grass_heap_extra_bytes());
    on[9] = 1, res_init();
    CHECK(sizes(1920, 1080, 1600, 900) && !on[0] && !on[1] && !on[9] && res_grass_cut_px() == 128);
    for (int i = 0; i < 512; i++) CHECK(!page[i]);
}
static void uhd(void) {
    set("OUTPUT_RES", "3840x2160");
    CHECK(sizes(1920, 1080, 1600, 900));   // not before the game knows
    res_init();
    // three outputs and three scenes more than shipped
    CHECK(sizes(3840, 2160, 3200, 1800) && res_heap_extra_kib() == 6 * 113664 && served[0] == 6 * 113664 && served[1] == 6 * 113664 && !served[2]);
    CHECK(on[0] && on[1] && at(16) == 3200 && at(20) == 1800 && word(32) == 3840 && word(36) == 2160 && word(48) == 3840 && word(52) == 2160 && !on[5]);
}
static void uhd_143(void) {   // the game multiplies by 3840 / 1920 itself, and knows its own scene
    version = 143, set("OUTPUT_RES", "3840x2160"), res_init();
    CHECK(on[0] && !on[1] && at(16) == 1600 && at(20) == 900);
}
static void handheld_143(void) {
    version = 143, handheld = 1, set("RENDER_SCALE", "100"), res_init();
    CHECK(on[0] && on[1] && at(16) == 1280 && at(20) == 720);
}
static void wide(void) {
    shaped = 1, set("OUTPUT_RES", "3440x1440"), res_init();
    CHECK(on[5] && on[6] && fabs(at(56) - 3440.0 / 1440) < 1e-6 && fabs(at(156) - 1290) < .01 && at(164) == 540 && at(152) == -at(156) && at(160) == -540);
}
static void wide_without_hud(void) {
    set("OUTPUT_RES", "3440x1440"), res_init();
    unsigned a[2]; res_asked(a);
    CHECK(sizes(2560, 1440, 2133, 1200) && a[0] == 3440 && !on[5]);
}
static void tall(void) {
    shaped = 1, set("OUTPUT_RES", "1600x1200"), set("VERT_PLUS", "1"), res_init(), res_fov_live();
    double half = 25.6 * 3.14159265358979 / 180;
    CHECK(on[7] && fabs(tan(half * at(60)) - tan(half) * 4 / 3) < 1e-5 && at(164) == 720);
    set("VERT_PLUS", "0"), res_fov_live();
    CHECK(!on[7] && at(60) == 1);
}
static void bad_values(void) {
    set("OUTPUT_RES", "1920x1080x"), set("RENDER_SCALE", "20"), set("SHADOW_RES", "1001"), set("TEX_HEAP_EXTRA_MB", "-5");
    CHECK(!res_heap_extra_kib() && !res_tex_heap_extra_bytes() && logs == 4);
}
static void budget(void) {   // a build with a plugin nobody knows: the shadow map and the grass must give way
    plugins_known = 0, patches_kib = 2048;
    set("OUTPUT_RES", "3840x2160"), set("RENDER_SCALE", "100"), set("SHADOW_RES", "4096"), set("GRASS_RANGE", "400"), set("TEX_HEAP_EXTRA_MB", "64");
    uint64_t targets = res_heap_extra_kib(), grass = res_grass_heap_extra_kib(), asked, given;
    CHECK(targets <= 990208 && targets > 900000 && grass && targets + grass <= 990208);
    CHECK(res_tex_heap_status(&asked, &given) == RES_TEX_BUDGET && asked == 66 * 1024 && !given);   // not one MiB is left
    CHECK(!res_tex_heap_pool_bytes());
}
static void textures(void) {
    pack = table(506880 + 3419000, &pack_n), patches_kib = 1024, set("TEX_HEAP_EXTRA_MB", "1024");
    uint64_t given;
    CHECK(res_tex_heap_status(NULL, &given) == RES_TEX_FULL && given == 3420024);   // the pack's and the patches'
    CHECK(res_tex_heap_pool_bytes() >= (given * 113 / 100) << 10 && res_tex_heap_pool_bytes() < (given * 113 / 100 + 2049) << 10);
    set("TEX_HEAP_EXTRA_MB", "9000"), CHECK(res_tex_heap_extra_bytes() >> 10 == 3420160);   // settled for this start
    CHECK(res_heapdef_tex_grown(pack, pack_n) && !res_heapdef_plain(pack, pack_n) && res_heapdef_file_tex_grow_kib("pack") == 3419000);
    fs_init();
    CHECK(built && served[2] == given && served[3] == given && !served[0] && !served[4]);
}
static void far_textures(void) {
    set("TEX_HEAP_EXTRA_MB", "8192"), on[9] = 1, res_init(), fs_init();
    CHECK(on[9] && served[2] == 8192 << 10 && served[3] == (8192 + 24) << 10);
}
static void near_textures(void) {   // the same where the set for far ones is off, and where pools have 32-bit offsets
    uint64_t given;
    set("TEX_HEAP_EXTRA_MB", "8192"), set("TEXPLACE_PATCH", "0");
    CHECK(res_tex_heap_status(NULL, &given) == RES_TEX_LIMIT && given == 6400 << 10);
}
static void pool_32(void) {
    uint64_t given;
    set("TEX_HEAP_EXTRA_MB", "4096"), set("POOL64_PATCH", "0");
    CHECK(res_tex_heap_status(NULL, &given) == RES_TEX_POOL32 && given == 3072 << 10);
}
static void other_heaps(void) {
    distance_mib = 64, nrooms = 1, set("GRASS_RANGE", "200"), set("SHADOW_RANGE", "150"), res_init(), fs_init();
    CHECK(built && actor_grown && served[5] == 65536 && served[6] == 65536 && served[7] == 8192 && served[4] == 9318 * 3);
    CHECK(at(128) == 125 && at(132) == 7.8125f && word(136) == 512 && word(140) == 256 && at(144) == 62.5f && res_grass_cut_px() == 256);
    CHECK(at(64) == 30 && at(76) == 240 && on[3] && on[4]);
    CHECK(at(168) == 0.74f && at(172) == 0.5f / 0.74f && at(176) == 1 && at(184) == 1);   // no blade past 1.35 times
}
static void near_grass(void) {   // less than that, and closer than usual: the root of the setting
    set("GRASS_RANGE", "144"), res_init(), CHECK(fabsf(at(168) - 1 / 1.2f) < 1e-6f && fabsf(at(172) - 1 / 1.2f) < 1e-6f);
}
static void grass_143(void) {
    version = 143, set("GRASS_RANGE", "400"), res_init(), CHECK(at(168) == 0.5f && at(172) == 0.5f && at(180) == 1);
}
static void grass_110(void) {
    version = 110, set("GRASS_RANGE", "400"), res_init(), CHECK(at(148) == 0.25f && at(168) == 0 && at(172) == 0);
}
static void mode_change(void) {
    version = 143, upscaler = UPSCALER_DLSS, set("OUTPUT_RES", "3840x2160"), set("DLSS", "performance"), res_init();
    CHECK(sizes(3840, 2160, 1920, 1080) && g_fnprof && res_dlss_lod_bias() == -1);
    CHECK(res_heap_extra_kib() == 6 * 113664);   // room for the 5/6 scene that dlaa brings
    static Cpu c;
    CHECK(!res_dlss_mode("quality"));   // the game's renderer is not known yet
    res_fn_hit(0x7000585bd0, 0x1234), c.x[3] = 3;
    CHECK(!g_fnprof && res_dlss_mode("dlaa") && sizes(3840, 2160, 3200, 1800) && at(16) == 1600);
    res_present(&c), res_present(&c);
    CHECK(calls == 1 && c.x[3] == 3 && !res_dlss_mode("dlaa"));
    res_dynres_live(), CHECK(on[8]);   // held for the upscaler
}
static void damaged(void) {   // no reading outside a table (run with -fsanitize=address) and no growth out of nothing
    size_t n; free(table(kib[2], &n));
    uint8_t good[1024], *z = malloc(4096); memcpy(good, raw, sizeof good);
    for (size_t i = 0; i < raw_n; i++) for (int k = 0; k < 6; k++) {
        memcpy(raw, good, raw_n);
        if (k < 4) raw[i] ^= (uint8_t[]){1, 0x80, 0xff, 0x10}[k];
        else memset(raw + i, k == 4 ? 0xff : 0, raw_n - i < 4 ? raw_n - i : 4);
        HeapTable t;
        if (!heap_table_open(&t, z, ZSTD_compress(z, 4096, raw, raw_n, 1), "")) continue;
        for (int h = 0; h < HEAPS; h++) {
            const int32_t *size = heap_table_size(&t, names[h + 2]);
            CHECK(!size || ((const uint8_t *)size >= t.raw && (const uint8_t *)size + 4 <= t.raw + t.size));
        }
        heap_table_close(&t);
    }
    for (size_t cut = 0; cut < raw_n; cut++) { HeapTable t; if (heap_table_open(&t, z, ZSTD_compress(z, 4096, good, cut, 1), "")) heap_table_size(&t, "Actor"), heap_table_close(&t); }
    CHECK(!res_heapdef_plain("no zstd at all", 14) && strstr(last_log, "not a zstd frame with a size; it does not stand in"));
    CHECK( !res_heapdef_tex_grown("", 0));
}

static const struct { const char *name; void (*run)(void); } cases[] = {
#define CASE(f) {#f, f}
    CASE(shipped), CASE(uhd), CASE(uhd_143), CASE(handheld_143), CASE(wide), CASE(wide_without_hud), CASE(tall), CASE(bad_values), CASE(budget),
    CASE(textures), CASE(far_textures), CASE(near_textures), CASE(pool_32), CASE(other_heaps), CASE(near_grass), CASE(grass_143), CASE(grass_110), CASE(mode_change), CASE(damaged)};
int main(int argc, char **argv) {
    int bad = 0, count = sizeof cases / sizeof *cases;
    for (int i = 0; i < count; i++) {
        if (argc > 1) {
            if (!strcmp(argv[1], cases[i].name)) return cases[i].run(), failed ? printf("%s: failed; last log: %s\n", argv[1], last_log), 1 : 0;
            continue;
        }
        char line[2000];
        snprintf(line, sizeof line, "\"%s\" %s", argv[0], cases[i].name);
        fflush(stdout);
        bad += system(line) != 0;
    }
    return printf("resolution: %d of %d cases passed\n", count - bad, count), bad != 0;
}
