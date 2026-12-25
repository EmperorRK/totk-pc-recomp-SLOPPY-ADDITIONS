// The rows of the inventory's effect list (runtime/armor_effects.c armor_effects_merge) and the tables behind them:
// clang -std=gnu11 -Iruntime -I<generated layout.h and patches.h> tests/armor_effects_test.c -o <out> && <out>.
// Opens no game and reads no game files.
#include "../runtime/armor_effects.c"

#include <stdarg.h>

const int rt_game_version = 121;
static int fails, checks;
#define CHECK(x) do { checks++; if (!(x)) fails++, printf("line %d: %s\n", __LINE__, #x); } while (0)

// The game has a text for some effects only; the menu's own words stand in for the rest
const char *armor_fx_text(const char *word, char *buf, size_t cap) {
    return snprintf(buf, cap, "%s", strncmp(word, "Mask", 4) ? word : "Disguise"), buf;
}
void plat_mutex_lock(PlatMutex *m) { (void)m; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; }
uint64_t plat_now_ns(void) { return 1; }
void plat_thread_priority(int p) { (void)p; }
int plat_thread_spawn(PlatThreadFn f, void *a, const char *n, size_t s) { (void)n, (void)s; return f(a), 1; }
void rt_log(const char *f, ...) { (void)f; }
int sarc_member(const uint8_t *p, size_t n, const char *m, size_t *at, size_t *size) { (void)p, (void)n, (void)m, (void)at, (void)size; return 0; }
const char *mods_mals_locale(void) { return "USen"; }
const char *romfs_find(const char *a, const char *b) { (void)a, (void)b; return NULL; }
void *romfs_read_plain(const char *r, size_t *n) { (void)r, (void)n; return NULL; }
int armor_effect_signs(const char *const *n, int c, uint8_t *o) { (void)n, (void)c, (void)o; return 0; }
int armor_piece(const char *actor, ArmorPiece *pc) {
    memset(pc, 0, sizeof *pc);
    if (strcmp(actor, "seven")) return 0;
    static const char *const fx[] = {"AttackUp", "ResistHot", "MaskAll", "MaskLynel", "NotAnEffect", "ResistCold", "SwimSpeedUp"};
    for (int i = 0; i < 7; i++) strcpy(pc->fx[pc->nfx++], fx[i]);
    return 1;
}
int inv_armor_name(Cpu *c, int32_t i, char n[64]) { (void)c, (void)i, (void)n; return 0; }
int inv_armor_rows(void) { return 0; }
int menu_ui_map(uint64_t s, float m[4]) { (void)s, (void)m; return 0; }
uint64_t menu_ui_find(uint64_t s, const char *part, const char *n) { (void)s, (void)part, (void)n; return 0; }
int menu_ui_focus(char *s, size_t n, uint64_t *k) { (void)s, (void)n, (void)k; return 0; }
int mem_guest_readable(uint64_t a, uint64_t n) { return a && n; }
uint64_t rt_call(Cpu *c, uint64_t f, int n, ...) { (void)c, (void)f, (void)n; return 0; }
void rt_register_host(uint64_t a, void (*f)(Cpu *)) { (void)a, (void)f; }

static ArmorEffectList list(int n, ...) {
    ArmorEffectList l = {.n = n, .primary = n > 0};
    va_list a;
    va_start(a, n);
    for (int i = 0; i < n; i++) l.effect[i] = (uint8_t)effect_id(va_arg(a, const char *));
    va_end(a);
    return l;
}
#define ID(x) effect_id(#x)

int main(void) {
    ArmorEffectEntry out[ARMOR_EFFECT_ROWS];
    CHECK(ID(EnableUseSwordBeam) == 71 && ID(AttackUp) == 14 && !effect_id("Nothing"));

    // one effect each, as the game has them already: nothing changes
    ArmorEffectList one[ARMOR_PARTS] = {list(1, "ResistCold"), list(1, "ResistCold"), list(0)};
    ArmorEffectEntry in[4] = {{ID(ResistCold), 2, 0, 0}};
    CHECK(armor_effects_merge(in, 1, one, out) == 1 && out[0].effect == ID(ResistCold) && out[0].level == 2);

    // second effects come after every first one, and the level counts all pieces
    ArmorEffectList two[ARMOR_PARTS] = {list(2, "AttackUp", "SwimSpeedUp"), list(2, "SwimSpeedUp", "ResistHot"), list(3, "QuietnessUp", "SwimSpeedUp", "AttackUp")};
    ArmorEffectEntry have[4] = {{ID(NoBurning), 0, 0, 1}, {ID(AttackUp), 1, 2, 0}, {ID(SwimSpeedUp), 1, 0, 0}, {ID(QuietnessUp), 1, 0, 0}};
    CHECK(armor_effects_merge(have, 4, two, out) == 5);
    CHECK(out[0].set_bonus && out[1].level == 2 && out[1].meal == 2 && out[2].level == 3 && out[3].level == 1);
    CHECK(out[4].effect == ID(ResistHot) && out[4].level == 1);

    // a set bonus stays apart from the same effect of a piece; the masks are one disguise
    ArmorEffectList masks[ARMOR_PARTS] = {list(2, "MaskAll", "MaskLynel"), list(1, "NoBurning"), list(1, "MaskBokoblin")};
    CHECK(armor_effects_merge(have, 1, masks, out) == 3 && out[1].effect == ID(MaskAll) && out[1].level == 2 && out[2].effect == ID(NoBurning));

    // climbing faster sideways joins the row of climbing faster, as on ZGW's Ravio's Bunny Suit Ears
    ArmorEffectList ears[ARMOR_PARTS] = {list(2, "ClimbSpeedUp", "ClimbSpeedUpOnlyHorizontaly"), list(0), list(1, "ClimbSpeedUpOnlyHorizontaly")};
    ArmorEffectEntry climb[4] = {{ID(ClimbSpeedUp), 1, 0, 0}};
    CHECK(armor_effects_merge(climb, 1, ears, out) == 1 && out[0].effect == ID(ClimbSpeedUp) && out[0].level == 2);
    CHECK(list_has(&ears[0], ID(ClimbSpeedUpOnlyHorizontaly)) && !same_effect(ID(ClimbSpeedUp), ID(DecreaseWallJumpStamina)));

    // full at the end
    ArmorEffectList many[ARMOR_PARTS];
    for (int p = 0; p < ARMOR_PARTS; p++) {
        many[p] = (ArmorEffectList){.n = ARMOR_PIECE_EFFECTS};
        for (int i = 0; i < ARMOR_PIECE_EFFECTS; i++) many[p].effect[i] = (uint8_t)(1 + p * ARMOR_PIECE_EFFECTS + i);
    }
    CHECK(armor_effects_merge(have, 4, many, out) == ARMOR_EFFECT_ROWS);

    // a piece as the files have it: unknown words dropped, same words once, asked for and then there
    CHECK(!piece("seven"));
    const ArmorEffectList *l = piece("seven");
    CHECK(l && l->n == 5 && !l->primary && l->effect[2] == ID(MaskAll) && l->effect[4] == ID(SwimSpeedUp));
    CHECK(!piece("none") && piece("none") && !piece("none")->n);

    // the game shows an effect only with an icon, so each of those has one here; two colours only on two-coloured icons
    for (int i = 1; i < ARMOR_EFFECT_COUNT; i++) {
        uint32_t a, b;
        int icon = armor_effect_icon(i, &a, &b);
        CHECK(icon < ICONS && (!armor_effect_native(i) || icon >= 0 || (i >= 35 && i <= 39)));
    }

    // cover_box walks the parent chain and hides the box when any ancestor is invisible or faded out
    static uint8_t parent[0xb0], child[0xb0];
    const float map[4] = {1.f / 1920, .5f, -1.f / 1080, .5f};
    float box[4];
    *(uint64_t *)(child + PANE_PARENT) = (uintptr_t)parent;
    *(float *)(child + PANE_SIZE) = 200; *(float *)(child + PANE_SIZE + 4) = 100;
    child[PANE_FLAGS] = parent[PANE_FLAGS] = 1;
    child[PANE_ALPHA] = parent[PANE_ALPHA] = 255;
    float *m = (float *)(child + PANE_MTX);
    m[0] = 1, m[5] = 1, m[3] = 0, m[7] = 0;
    CHECK(cover_box((uintptr_t)child, map, box) && fabsf(box[0] - (960 - 100) / 1920.f) < 1e-5f);
    parent[PANE_ALPHA] = 0;
    CHECK(!cover_box((uintptr_t)child, map, box));
    parent[PANE_ALPHA] = 255, parent[PANE_FLAGS] = 0;
    CHECK(!cover_box((uintptr_t)child, map, box));
    // the last view goes with the screen, however fresh it is
    static uint8_t screen[SCR_STATE + 1];
    CHECK(!armor_effects_live());
    atomic_store(&view_ns, 1), atomic_store(&view_scr, (uintptr_t)screen);
    CHECK(!armor_effects_live());
    screen[SCR_STATE] = STATE_OPEN;
    CHECK(armor_effects_live());
    printf("%d checks, %d failed\n", checks, fails);
    return fails != 0;
}
