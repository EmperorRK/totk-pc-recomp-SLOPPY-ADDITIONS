// mods.c, mods_exefs.c, mods_merge.c and mods_patches.c on a folder of made up mods, driven by what mods.h offers;
// tests/stand_in.h has the rest of the runtime. Prints everything they say, find and store; tests/mods_list_check.py
// compares it.
//
// check <folder>: game/mods holds the mods; menu.txt what the menu is asked for, "<what> <row> <a> <b>" a line
#include "stand_in.h"

#include "mods.h"
#include "ov.h"
#include "texpacks.h"

// main: code to 0x1000, sealed data to 0x3000, then plain data. Always at one address, which goes into some of its words.
#ifdef _WIN32
#include <windows.h>
#define MAP(at, n) VirtualAlloc((void *)(at), n, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE)
#else
#include <sys/mman.h>
#define MAP(at, n) mmap((void *)(at), n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0)
#endif
enum { IMAGE = 0x4000 };
static uint8_t *image;

// ---- settings and the game
int cfg_bool(const char *key) { const char *v = cfg_get(key); return v && *v && strcmp(v, "0"); }
int cfg_own_bool(const char *key) { return cfg_bool(key); }
int cfg_from_env(const char *key) { return !strcmp(key, cfg_value("from_env")); }
int rt_knob(const char *name, const char *standard) { (void)name; return atoi(standard); }
const int rt_game_version = 121;
int ov_pt_br_pack_active(void) { return cfg_bool("portuguese"); }
int plugins_has_zgw_heap(void) { return 7; }
int ldr_count(void) { return 2; }
const RtLoaded *ldr_module(int i) {
    static RtLoaded m[2];
    m[0].name = "rtld", m[1].name = "main";
    m[1].base = (uintptr_t)image, m[1].size = IMAGE, m[1].text_end = 0x1000;
    return i >= 0 && i < 2 ? &m[i] : NULL;
}

// ---- memory: what a page allows is kept here, and a write to a sealed page is seen by its sum
static int page_prot[4] = {PLAT_PROT_READ, PLAT_PROT_READ, PLAT_PROT_READ, PLAT_PROT_RW};
int plat_mem_state(uint64_t addr, uint64_t limit, uint64_t *end) {
    uint64_t page = (addr - (uintptr_t)image) >> 12, to = page;
    while (to < 4 && page_prot[to] == page_prot[page]) to++;
    *end = (uintptr_t)image + (to << 12);
    if (*end > limit) *end = limit;
    return page_prot[page];
}
int plat_mem_protect(uint64_t addr, uint64_t n, int prot) {
    uint64_t page = (addr - (uintptr_t)image) >> 12;
    if (cfg_bool("sealed_for_good") && page == 2) return 0;
    for (; n; n -= 0x1000) page_prot[page++] = prot;
    return 1;
}

// ---- the system
uint32_t plat_cpu_usable(void) { return 1; }
PlatThread *plat_thread_new(void (*fn)(void *), void *arg, const char *name) { (void)fn; (void)arg; (void)name; return NULL; }
void plat_thread_join(PlatThread *t) { (void)t; }
int plat_file_id(PlatFile *f, PlatFileId *id) {
    fseek((FILE *)f, 0, SEEK_END);
    memset(id, 0, sizeof *id);
    id->size = (uint64_t)ftell((FILE *)f);
    return 1;
}
unsigned long long ZSTD_getFrameContentSize(const void *src, size_t n) { return n ? *(const uint8_t *)src * 4096ull : 0; }

// ---- texture packs
int texpacks_staging(const char *name) { return !strncmp(name, ".texpack-import-", 16); }
uint64_t texpacks_inspect(const char *romfs, int *hdpack_4k) { *hdpack_4k = strstr(romfs, "HD") != NULL; return strlen(romfs) - strlen(root); }
int texpacks_only(const char *romfs) { return strstr(romfs, "HD") != NULL; }

static void peeked(const char *name, const char *romfs, void *ctx) { say("%s %s: %s", (const char *)ctx, name, romfs); }

static void show_mods(void) {
    say("%d mods, ZGW %d, changed %d, cel %d, merged \"%s\" for %d, poses %s", mods_count(), mods_zgw_on(), mods_changed(),
        mods_cel_patch_waiting(), mods_merged_romfs(), mods_merged_owner_index(), mods_zgw_poses() ? mods_zgw_poses() : "none");
    for (int i = 0; i < mods_count(); i++) {
        const ModInfo *m = mods_at(i);
        say("%d \"%s\" id %d kind %d on %d problem %d no code %d %d", i, m->name, m->id, m->kind, m->enabled, m->problem,
            m->no_code, m->without_code);
        say("  roots \"%s\" \"%s\" \"%s\"", m->romfs, m->exefs, m->cheats);
        say("  code \"%s\" unsupported %u other %u note \"%s\" pending %u %08X data %u overrides \"%s\"", m->code, m->unsupported,
            m->other_version, m->note, m->pending, m->pending_key, m->data_bytes, m->overrides);
        say("  plugins %d hooks %d file \"%s\" note \"%s\" off \"%s\" size %d grow %d hd %d only %d", m->nplugins, m->plugin_hooks,
            m->plugin_file, m->plugin_note, m->plugin_off, (int)m->archive_size, (int)m->texture_grow_kib, m->hdpack_4k,
            m->textures_only);
        for (int k = 0; k < m->nsets; k++) say("  set %08X", m->sets[k]);
        for (int k = 0; k < m->ndata; k++) say("  data %08X", m->data[k]);
        for (int k = 0; k < m->nplugins; k++) say("  plugin %08X %08X", m->plugin_keys[k], m->plugin_contents[k]);
        for (int k = 0; k < m->option_count; k++)
            say("  option %s/%s %d", m->options[k].group, m->options[k].name, m->options[k].selected);
        for (int k = 0; k < m->patch_count; k++)
            say("  patch %s \"%s\" state %d want %d %s", m->patches[k].id, m->patches[k].label, m->patches[k].state,
                m->patches[k].want, m->patches[k].romfs);
    }
}

static void show_conflicts(void) {
    for (int i = 0; i < mods_conflict_count(); i++) {
        const ModConflict *c = mods_conflict_at(i);
        say("conflict %d over %d in %d: %u", c->winner, c->loser, c->part, c->count);
    }
    say("outside the table: %d", mods_conflict_at(-1) || mods_conflict_at(mods_conflict_count()));
}

static void show_waiting(void) {
    uint32_t a = 1, b = 2;
    int n = mods_exefs_pending(&a), m = mods_merge_pending(&b);
    say("waiting: %d %08X, merge %d %08X", n, a, m, b);
}

static void show_image(void) {
    const char *by;
    int state = mods_descend_state(&by);
    say("image %08X %08X %08X %08X, sealed %d%d%d%d, descend %d %d \"%s\"", sum(image, 0x1000), sum(image + 0x1000, 0x1000),
        sum(image + 0x2000, 0x1000), sum(image + 0x3000, 0x1000), page_prot[0], page_prot[1], page_prot[2], page_prot[3],
        state, mods_descend_usable(), by);
}

static int store(uint64_t addr, const uint8_t *bytes, int n) {
    say("store %X: %d bytes %08X", (unsigned)(addr - (uintptr_t)image), n, sum(bytes, (size_t)n));
    if (cfg_bool("sealed_for_good") && addr - (uintptr_t)image >= 0x2000 && addr - (uintptr_t)image < 0x3000) return 0;
    memcpy((void *)(uintptr_t)addr, bytes, (size_t)n);
    return 1;
}

static void fill_image(void) {   // code has gaps of zeros in it
    for (int i = 0; i < IMAGE; i++) image[i] = i < 0x1000 && i & 0x80 ? 0 : (uint8_t)(i * 7 + 1);
}

static void menu(void) {
    char what[32];
    int row, a, b;
    FILE *f = open_in("menu.txt");
    while (f && fscanf(f, "%31s %d %d %d", what, &row, &a, &b) == 4) {
        if (!strcmp(what, "on")) mods_set_enabled(row, a);
        if (!strcmp(what, "no_code")) mods_set_no_code(row, a);
        if (!strcmp(what, "move")) mods_move(row, a);
        if (!strcmp(what, "patch")) mods_set_patch(row, a, b);
        if (!strcmp(what, "option")) say("option %d", mods_select_option(row, a));
        if (!strcmp(what, "cel")) setting_put("TOTK_CEL_SHADING", a ? "1" : "0");
        say("%s %d %d %d: changed %d, cel %d, ZGW %d", what, row, a, b, mods_changed(), mods_cel_patch_waiting(), mods_zgw_on());
    }
    if (f) fclose(f);
}

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    stand_in(argv[1]);
    image = MAP(0x500000000ull, IMAGE);
    if (image != (uint8_t *)0x500000000ull) return 2;
    say("build %s, ZGW before the scan %d", mods_main_build_id(), mods_zgw_on());
    mods_peek_romfs(peeked, "peek");
    say("textures of the patches: %d KiB", (int)mods_patch_tex_kib());
    mods_scan(), mods_scan();
    say("folder %s", mods_dir());
    show_mods(), show_waiting();
    fill_image();
    mods_exefs_switch();
    show_image(), show_conflicts();
    for (int i = 0; i < mods_count(); i++) {   // each by itself, into code that is as it was
        fill_image();
        const ModInfo *m = mods_at(i);
        say("alone: %s %ld", m->name, mods_exefs_data(m, (uintptr_t)image, IMAGE, 0x1000, i & 1 ? store : NULL));
        show_image();
    }
    for (int set = 0; set < sets_n; set++)
        if (set_on[set] && !(set % 3)) mods_plugin_off(set, "it wrote elsewhere");
    show_conflicts();
    menu();
    mods_rescan();   // the next start
    say("---- the next start");
    mods_scan();
    show_mods(), show_waiting();
    fill_image();
    mods_exefs_apply((uintptr_t)image, IMAGE, 0x1000, store);
    show_image(), show_conflicts();
    return 0;
}
