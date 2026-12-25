// cheats.c, cheat_vm.c and mods_rebuild.c against a folder of made up mods, driven only by what cheats.h offers; tests/stand_in.h
// has the rest. Prints everything they say and do; tests/cheats_files_check.py compares it.
//
// check <folder>: <folder>/mods.txt has a mod a line, "<enabled 0|1> <folder's name>"
#include "stand_in.h"

#include "cheats.h"
#include "input.h"

static uint8_t heap[0x1000] __attribute__((aligned(4096)));
static uint8_t image[0x3000] __attribute__((aligned(4096)));

// ---- the game: its image is one page of code, one of constants and one of data
int ldr_count(void) { return 1; }
const RtLoaded *ldr_module(int i) {
    static RtLoaded m;
    (void)i;
    m.base = (uintptr_t)image, m.size = sizeof image, m.text_end = 0xF00;
    return &m;
}
int ldr_plugins_gone(uint32_t *key) { int n = atoi(cfg_value("gone")); if (n) *key ^= 0x55u; return n; }
const RtGuestLayout *mem_layout(void) { static RtGuestLayout l; l.heap.base = (uintptr_t)heap; return &l; }
uint32_t mem_query(uint64_t a, RtMemoryInfo *out) {
    memset(out, 0, sizeof *out);
    if (a < (uintptr_t)heap || a >= (uintptr_t)heap + sizeof heap) return 1;
    out->base = (uintptr_t)heap, out->size = sizeof heap, out->state = 1, out->perm = 3;
    return 0;
}
int plat_mem_state(uint64_t addr, uint64_t limit, uint64_t *end) { (void)addr; *end = limit; return PLAT_PROT_RW; }
int plat_mem_protect(uint64_t addr, uint64_t n, int prot) { (void)addr; (void)n; (void)prot; return 1; }

// ---- the mods
static ModInfo mods[64];
static int mods_n;
void mods_scan(void) {
    FILE *f = open_in("mods.txt");
    char name[200];
    int enabled;
    while (f && mods_n < 64 && fscanf(f, "%d %199[^\r\n]", &enabled, name) == 2) {
        ModInfo *m = &mods[mods_n++];
        snprintf(m->name, sizeof m->name, "%s", name);
        m->enabled = enabled;
        char folder[1024];
        struct stat st;
        snprintf(folder, sizeof folder, "%s/mods/%s/cheats", root, name);
        if (!stat(folder, &st)) snprintf(m->cheats, sizeof m->cheats, "%s", folder);
    }
    if (f) fclose(f);
}
int mods_count(void) { return mods_n; }
ModInfo *mods_at(int i) { return &mods[i]; }
int mods_exefs_pending(uint32_t *key) { int n = atoi(cfg_value("exefs")); if (n) *key ^= 0x77u; return n; }
int mods_merge_pending(uint32_t *key) { int n = atoi(cfg_value("merge")); if (n) *key ^= 0x99u; return n; }

const char *mods_main_build_id(void) {
    static char id[65];
    uint8_t head[0x60];
    FILE *f = open_in("exefs/main");
    if (f && fread(head, 1, sizeof head, f) == sizeof head && !memcmp(head, "NSO0", 4))
        for (int i = 0; i < 32; i++) sprintf(id + 2 * i, "%02x", head[0x40 + i]);
    if (f) fclose(f);
    return id;
}

static uint64_t held;
void input_poll(uint64_t *b, int32_t *lx, int32_t *ly, int32_t *rx, int32_t *ry) { *b = held, *lx = *ly = *rx = *ry = 0; }

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    stand_in(argv[1]);

    cheats_init();
    say("file %s, %d cheats, rebuild %d", cheats_file(), cheats_count(), cheats_rebuild_pending());
    say("outside: %d %d", cheats_info(-1) != NULL, cheats_info(cheats_count()) != NULL);
    for (int i = 0; i < cheats_count(); i++) {
        const CheatInfo *c = cheats_info(i);
        char text[80];
        say("%d %s/%s: kind %d on %d key %s buttons %s (%s)", i, c->mod, c->name, c->kind, cheats_on(i), c->key,
            cheats_buttons(c->buttons, text, sizeof text), c->note);
    }
    static const uint64_t pads[] = {0, 0x1, 0x3, 0x300, 0xFFFFFF, 0x40, 0, 0x2000};
    for (int round = 0; round < 3; round++) {
        for (uint64_t frame = round ? 100 : 58; frame < (round ? 108 : 66); frame++) {
            held = pads[frame & 7];
            cheats_frame(frame);
            say("frame %d: %08X %08X", (int)frame, sum(heap, sizeof heap), sum(image, sizeof image));
        }
        for (int i = 0; round < 2 && i < cheats_count(); i++) if ((i + round) % 3) cheats_set(i, !cheats_on(i));
    }
    cheats_set(-1, 1), cheats_set(cheats_count(), 1);
    cheats_rebuild_allow();
    return 0;
}
