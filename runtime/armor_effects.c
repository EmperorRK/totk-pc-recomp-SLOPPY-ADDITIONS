// Every effect of an armour piece in the game's own inventory. The icon on a piece in the grid and the list beside Link
// both come from RSDB/PouchActorInfo, which holds one ArmorEffectType per piece; a piece may have several (ArmorEffect
// in its ArmorParam, runtime/armor_data.c), as many of ZGW's do. The effects all work, the inventory just leaves them out.
//
// Two host calls (recomp/patches-v121.txt, set armor_effects), both on the game's thread:
// - list_hook: the game has collected the rows of the list beside Link and is about to show them. The rows of the worn
//   pieces' other effects are put in. The game's list has four places and no icon or text for some effects; what it
//   cannot show is drawn over the picture (runtime/ui/armor_effects_ui.cpp), and past four rows the whole list is, closer
//   together.
// - frame_hook: the inventory's update. While the armour grid is there it reads where the cells are and which piece is in
//   each, for the icons drawn under the game's one.
// The pieces are read from the game's files by a worker, never on the game's thread; a list built before that is built
// again once the worn pieces are known.
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "armor_effects.h"
#include "fs.h"
#include "gamefile.h"
#include "host.h"
#include "input.h"
#include "inv_cam.h"
#include "layout.h"
#include "mods.h"
#include "patches.h"
#include "platform/platform.h"

int sarc_member(const uint8_t *p, size_t n, const char *name, size_t *at, size_t *size);   // camera_speed.c

// ---- the effects, by the game's id (its enum ArmorEffectType)

static const char *const words[ARMOR_EFFECT_COUNT] = {
    "None", "ResistHot", "ResistBurn", "ResistCold", "ResistElectric", "ResitLightning", "ResistFreeze", "ResistAncient",
    "SwimSpeedUp", "DecreaseSwimStamina", "SpinAttack", "ClimbWaterfall", "ClimbSpeedUp", "ClimbSpeedUpOnlyHorizontaly",
    "AttackUp", "AttackUpCold", "AttackUpHot", "AttackUpThunderstorm", "AttackUpDark", "AttackUpBone", "QuietnessUp",
    "SandMoveUp", "SnowMoveUp", "WakeWind", "TwiceJump", "EmergencyAvoid", "DefenseUp", "AllSpeed", "MiasmaGuard",
    "MaskBokoblin", "MaskMoriblin", "MaskLizalfos", "MaskLynel", "YigaDisguise", "StalDisguise", "LifeRecover",
    "LifeMaxUp", "StaminaRecover", "ExStaminaMaxUp", "LifeRepair", "DivingMobilityUp", "NotSlippy", "Moisturizing",
    "LightEmission", "RupeeGuard", "FallResist", "SwordBeamUp", "VisualizeLife", "NightMoveSpeedUp", "NightGlow",
    "DecreaseWallJumpStamina", "DecreaseChargeAttackStamina", "EmitTerror", "NoBurning", "NoFallDamage", "NoSlip",
    "RupeeGuardRate", "MaskAll", "DecreaseZonauEnergy", "ZonauEnergyHealUp", "MaskHorablin", "MiasmaDefenseUp",
    "ChargePowerUpCold", "ChargePowerUpHot", "ChargePowerUpThunderstorm", "LightFootprint", "SoulPowerUpLightning",
    "SoulPowerUpWater", "SoulPowerUpWind", "SoulPowerUpFire", "SoulPowerUpSpirit", "EnableUseSwordBeam"};

const char *armor_effect_word(int id) { return id > 0 && id < ARMOR_EFFECT_COUNT ? words[id] : ""; }

static int effect_id(const char *word) {
    for (int i = 1; i < ARMOR_EFFECT_COUNT; i++)
        if (!strcmp(words[i], word)) return i;
    return 0;
}

// The game leaves some effects out of its lists (main+0xb7eb60 on 1.2.1) or has no icon for them.
int armor_effect_native(int id) {
    static const uint8_t without[] = {0, 7, 10, 11, 13, 18, 19, 23, 24, 25, 29, 30, 31, 32, 33, 42, 47, 49, 52, 57, 60,
                                      66, 67, 68, 69, 70, 71};
    if (id <= 0 || id >= ARMOR_EFFECT_COUNT) return 0;
    for (size_t i = 0; i < sizeof without; i++)
        if (without[i] == id) return 0;
    return 1;
}

// The icons and colours the game gives each effect (animation PaBonusIcon_00_Pattern of the common layouts). The effects
// it leaves out get the icon of the closest one, or none.
static const char *const icon_names[] = {
    "Hot", "Fire", "Cool", "Elect", "Elect2", "Swim", "Mountain", "AttackCook", "AttackCold", "AttackHot", "AttackThun",
    "Noise", "Sabaku", "ShieldCook", "GoGo", "MiasmaGuard", "NoMark", "Diving", "Slip", "Luminous", "Rupee",
    "DecreaseZonauEnergy"};
enum { I_HOT, I_FIRE, I_COOL, I_ELECT, I_ELECT2, I_SWIM, I_MOUNTAIN, I_ATTACK, I_ATTACK_COLD, I_ATTACK_HOT, I_ATTACK_THUNDER,
       I_NOISE, I_SAND, I_SHIELD, I_GOGO, I_GLOOM, I_NOMARK, I_DIVING, I_SLIP, I_GLOW, I_RUPEE, I_ENERGY, ICONS };
_Static_assert(ICONS <= ARMOR_EFFECT_ICONS && ICONS == sizeof icon_names / sizeof *icon_names, "one name per icon");
#define CREAM 0xfffcc6
#define ORANGE 0xffb200
static const struct { uint8_t effect, icon; uint32_t dark, light; } icons[] = {
    {1, I_HOT, 0, 0xff5000}, {2, I_FIRE, 0, 0xff0c0c}, {53, I_FIRE, 0, 0xff0c0c}, {3, I_COOL, 0, 0x48efff},
    {6, I_COOL, 0, CREAM}, {4, I_ELECT, 0, 0xdcdc00}, {5, I_ELECT2, 0, CREAM}, {8, I_SWIM, 0, 0x58e5ff},
    {9, I_SWIM, 0, 0x58e5ff}, {12, I_MOUNTAIN, 0, 0x3e9d00}, {13, I_MOUNTAIN, 0, 0x3e9d00}, {50, I_MOUNTAIN, 0, 0x3e9d00},
    {14, I_ATTACK, 0, CREAM}, {51, I_ATTACK, 0, CREAM}, {15, I_ATTACK_COLD, 0x48efff, CREAM},
    {62, I_ATTACK_COLD, 0x48efff, CREAM}, {16, I_ATTACK_HOT, 0xff5000, CREAM}, {63, I_ATTACK_HOT, 0xff5000, CREAM},
    {17, I_ATTACK_THUNDER, 0xdcdc00, CREAM}, {64, I_ATTACK_THUNDER, 0xdcdc00, CREAM}, {20, I_NOISE, 0, 0xb400ff},
    {48, I_NOISE, 0, 0xb400ff}, {21, I_SAND, 0, 0xc5a028}, {22, I_SAND, 0, 0xc8ffff}, {26, I_SHIELD, 0, CREAM},
    {27, I_GOGO, 0, 0x0040ff}, {28, I_GLOOM, 0, 0x00a185}, {61, I_GLOOM, 0, 0x00a185}, {34, I_NOMARK, 0, ORANGE},
    {46, I_NOMARK, 0, ORANGE}, {71, I_NOMARK, 0, ORANGE}, {29, I_NOMARK, 0, ORANGE}, {30, I_NOMARK, 0, ORANGE},
    {31, I_NOMARK, 0, ORANGE}, {32, I_NOMARK, 0, ORANGE}, {33, I_NOMARK, 0, ORANGE}, {57, I_NOMARK, 0, ORANGE},
    {60, I_NOMARK, 0, ORANGE}, {40, I_DIVING, 0, 0xb400ff}, {54, I_DIVING, 0, 0xb400ff}, {45, I_DIVING, 0, 0xff0c0c},
    {41, I_SLIP, 0, 0x48efff}, {55, I_SLIP, 0, 0x48efff}, {42, I_SLIP, 0, 0x48efff}, {43, I_GLOW, 0, ORANGE},
    {65, I_GLOW, 0, ORANGE}, {49, I_GLOW, 0, ORANGE}, {44, I_RUPEE, 0, 0x3e9d00}, {56, I_RUPEE, 0, 0x3e9d00},
    {58, I_ENERGY, 0, 0x00a183}, {59, I_ENERGY, 0, 0x00a183}};

int armor_effect_icon(int id, uint32_t *dark, uint32_t *light) {
    for (size_t i = 0; i < sizeof icons / sizeof *icons; i++)
        if (icons[i].effect == id) return *dark = icons[i].dark, *light = icons[i].light, icons[i].icon;
    return -1;
}

static uint8_t *icon_pixels;
static _Atomic int icon_side;            // set once icon_pixels is filled

const uint8_t *armor_effect_icons(int *side) {
    *side = atomic_load(&icon_side);
    return *side ? icon_pixels : NULL;
}

static PlatMutex lock = PLAT_MUTEX_INIT;
static char game_text[ARMOR_EFFECT_COUNT][64];   // StaticMsg/Buff.msbt in the game's language; under lock

const char *armor_effect_text(int id, char *buf, size_t cap) {
    const char *word = armor_effect_word(id);
    plat_mutex_lock(&lock);
    int known = *word && game_text[id][0];
    if (known) snprintf(buf, cap, "%s", game_text[id]);
    plat_mutex_unlock(&lock);
    return known ? buf : armor_fx_text(word, buf, cap);
}

static void buff_label(const char *label, size_t len, const uint8_t *txt, size_t txt_n, uint32_t index, void *ctx) {
    char (*to)[64] = ctx;
    for (int i = 1; i < ARMOR_EFFECT_COUNT; i++)
        if (strlen(words[i]) == len && !memcmp(words[i], label, len)) msbt_text(txt, txt_n, index, to[i], sizeof to[i]);
}

static void texts_load(void) {
    static char read[ARMOR_EFFECT_COUNT][64];
    char prefix[32];
    snprintf(prefix, sizeof prefix, "Mals/%s.Product.", mods_mals_locale());
    const char *rel = romfs_find(prefix, ".sarc.zs");
    size_t n = 0, at, size;
    uint8_t *sarc = rel ? romfs_read_plain(rel, &n) : NULL;
    if (sarc && sarc_member(sarc, n, "StaticMsg/Buff.msbt", &at, &size)) msbt_each(sarc + at, size, buff_label, read);
    free(sarc);
    plat_mutex_lock(&lock);
    memcpy(game_text, read, sizeof game_text);
    plat_mutex_unlock(&lock);
}

// Two effects are one row when the player reads the same words: the masks of the monsters are all a disguise. Climbing
// faster sideways only is part of climbing faster; the game has no text for it, and ours would repeat the game's row.
static int same_effect(int a, int b) {
    enum { CLIMB = 12, CLIMB_SIDEWAYS = 13 };
    if (a == b || (a == CLIMB && b == CLIMB_SIDEWAYS) || (a == CLIMB_SIDEWAYS && b == CLIMB)) return 1;
    char x[96], y[96];
    return !strcmp(armor_effect_text(a, x, sizeof x), armor_effect_text(b, y, sizeof y));
}

static int list_has(const ArmorEffectList *l, int id) {
    for (int i = 0; i < l->n; i++)
        if (same_effect(l->effect[i], id)) return 1;
    return 0;
}

int armor_effects_merge(const ArmorEffectEntry *in, int n, const ArmorEffectList worn[ARMOR_PARTS], ArmorEffectEntry *out) {
    int k = 0;
    for (int i = 0; i < n && k < ARMOR_EFFECT_ROWS; i++) out[k++] = in[i];
    for (int at = 0; at < ARMOR_PIECE_EFFECTS; at++)      // every piece's first effect, then every second one
        for (int p = 0; p < ARMOR_PARTS; p++) {
            if (at >= worn[p].n) continue;
            int id = worn[p].effect[at], row = 0, pieces = 0;
            while (row < k && (out[row].set_bonus || !same_effect(out[row].effect, id))) row++;
            for (int q = 0; q < ARMOR_PARTS; q++) pieces += list_has(&worn[q], id);
            if (row < k) {
                if (out[row].level < pieces) out[row].level = pieces;
            } else if (k < ARMOR_EFFECT_ROWS) out[k++] = (ArmorEffectEntry){.effect = id, .level = pieces};
        }
    return k;
}

// ---- the pieces, read by a worker and kept for the run

enum { SLOTS = 4096, WAITING = 1024 };   // ZGW and the game together have about 1600 pieces
typedef struct {
    char actor[ARMOR_ACTOR];
    _Atomic int state;                   // 0 free, 1 asked for, 2 read
    ArmorEffectList list;
} Known;
static Known known[SLOTS];               // filled by the game's thread, answered by the worker
static Known *waiting[WAITING];
static _Atomic unsigned asked, answered;
static _Atomic int working;

typedef struct { uint8_t *file; size_t n; Byml b; uint32_t rows; int read; } PouchInfo;

// The effect the game's lists read for a piece, 0 none. The rows are sorted by their id.
static int pouch_effect(PouchInfo *info, const char *actor) {
    uint8_t t;
    if (!info->read) {
        info->read = 1;
        const char *rel = romfs_find("RSDB/PouchActorInfo.Product.", ".rstbl.byml.zs");
        info->file = rel ? romfs_read_plain(rel, &info->n) : NULL;
        if (info->file && byml_open(&info->b, info->file, info->n) && info->file[info->b.root] == BY_ARRAY)
            info->rows = byml_u24(&info->b, info->file + info->b.root + 1);
        else rt_log("armor effects: the pouch table could not be read");
    }
    for (uint32_t lo = 0, hi = info->rows; lo < hi;) {
        uint32_t mid = (lo + hi) / 2, row;
        const char *id = byml_at(&info->b, info->b.root, mid, &t, &row) && t == BY_DICT ? byml_str(&info->b, row, "__RowId") : NULL;
        if (!id) return 0;
        int c = strcmp(id, actor);
        if (!c) {
            const char *w = byml_str(&info->b, row, "ArmorEffectType");
            return w ? effect_id(w) : 0;
        }
        if (c < 0) lo = mid + 1;
        else hi = mid;
    }
    return 0;
}

static void piece_effects(PouchInfo *info, const char *actor, ArmorEffectList *l) {
    ArmorPiece pc;
    memset(l, 0, sizeof *l);
    int first = pouch_effect(info, actor);
    if (first) l->effect[l->n++] = (uint8_t)first, l->primary = armor_effect_native(first);
    if (!armor_piece(actor, &pc)) return;
    for (int i = 0; i < pc.nfx && l->n < ARMOR_PIECE_EFFECTS; i++) {
        int id = effect_id(pc.fx[i]);
        if (id && !list_has(l, id)) l->effect[l->n++] = (uint8_t)id;
    }
}

static void worker(void *arg) {
    (void)arg;
    static PouchInfo info;
    static int texts;
    plat_thread_priority(PLAT_PRIO_BELOW_NORMAL);
    if (!texts) {
        texts_load(), texts = 1;
        icon_pixels = malloc((size_t)ARMOR_EFFECT_ICONS * ARMOR_SIGN * ARMOR_SIGN * 4);
        if (icon_pixels) atomic_store(&icon_side, armor_effect_signs(icon_names, ICONS, icon_pixels));
    }
    do {
        while (atomic_load(&answered) != atomic_load(&asked)) {
            Known *k = waiting[atomic_load(&answered) % WAITING];
            piece_effects(&info, k->actor, &k->list);
            atomic_store(&k->state, 2);
            atomic_fetch_add(&answered, 1);
        }
        atomic_store(&working, 0);
        // a piece asked for between the last look and here has no worker yet
    } while (atomic_load(&answered) != atomic_load(&asked) && !atomic_exchange(&working, 1));
}

// The effects of a piece, NULL until the worker has them. The game's thread only.
static const ArmorEffectList *piece(const char *actor) {
    uint32_t h = 2166136261u;
    for (const char *s = actor; *s; s++) h = (h ^ (uint8_t)*s) * 16777619u;
    for (int i = 0; i < 64; i++) {
        Known *k = &known[(h + (uint32_t)i) % SLOTS];
        int state = atomic_load(&k->state);
        if (state && !strcmp(k->actor, actor)) return state == 2 ? &k->list : NULL;
        if (state) continue;
        if (atomic_load(&asked) - atomic_load(&answered) >= WAITING) return NULL;
        snprintf(k->actor, sizeof k->actor, "%s", actor);
        atomic_store(&k->state, 1);
        waiting[atomic_load(&asked) % WAITING] = k;
        atomic_fetch_add(&asked, 1);
        if (!atomic_exchange(&working, 1) && !plat_thread_spawn(worker, NULL, "armor-effects", 0)) atomic_store(&working, 0);
        return NULL;
    }
    return NULL;
}

// ---- the game's side

static ArmorEffectView view;             // under lock
static _Atomic uint64_t view_ns;         // when the inventory's update last ran with something to draw
static _Atomic uint64_t view_scr;        // the inventory's screen then

enum {
    SCR_BUTTONS = 0x1e0, SCR_SHOWN_FRAMES = 0x258, SCR_STATE = 0x16e, STATE_OPEN = 2,
    HOLDER_LIST = 0x38, GRID_ROWS = 0x30, GRID_COLS = 0x34, GRID_PAGES = 0x58, GRID_PAGE = 0x60, PAGE_ROW = 0x38, PAGE_CELLS = 0x28,
    POUCH_TAB = 0x18c, TAB_ARMOR = 0, PAGES_MAX = 16,
    BTN_LAYOUT = 0x20, LYT_ROOT = 0x18, PANE_PARENT = 0x18, PANE_SIZE = 0x50, PANE_FLAGS = 0x58, PANE_ALPHA = 0x5a, PANE_MTX = 0x70, NODE_BUTTON = 0x18,
    RING_ROWS = 4,
};
static const struct Game { uint64_t pouch_mgr, gmd_slot, get_struct, get_int; int grid_list; } // armor_sets.c has the same
    V121 = {0x46cbc98, 0x462e3d8, 0x80e6c4, 0x882864, 0xa0}, V143 = {0x3a81678, 0x395dff0, 0x16fac0, 0x19f9d4, 0xa8};
#define GAME (RT_V143 ? &V143 : &V121)

static uint64_t ptr(uint64_t at) {
    uint64_t p = 0;
    return at >= 0x10000 && mem_guest_readable(at, 8) ? memcpy(&p, (const void *)(uintptr_t)at, 8), p : 0;
}
static int32_t s32(uint64_t at) {
    int32_t v = -1;
    return at >= 0x10000 && mem_guest_readable(at, 4) ? memcpy(&v, (const void *)(uintptr_t)at, 4), v : -1;
}

// The pouch slots of what Link wears, -1 none. 0 when the game does not say.
static int worn_slots(Cpu *c, int32_t slot[ARMOR_PARTS]) {
    static const uint32_t part[ARMOR_PARTS] = {0x05777012, 0xedb97ebf, 0xeecbbe92};
    const struct Game *g = GAME;
    uint64_t pm = ptr(MOD_MAIN_BASE + g->pouch_mgr), gmd = ptr(ptr(MOD_MAIN_BASE + g->gmd_slot));
    if (!pm || !gmd) return 0;
    uint32_t copy = (uint32_t)s32(pm + 0x188);
    uint64_t pouch = pm + 8 + (copy < 2 ? copy : 0) * 0xc0ull + 0x40;
    Cpu keep = *c;                       // the hooks stand in the middle of a function: every register stays
    uint64_t sp = (c->sp - 0x400) & ~15ull, handle = sp + 0x100, out = sp + 0x140;
    c->sp = sp;
    memset((void *)(uintptr_t)handle, 0, 0x10);
    int ok = (int)(rt_call(c, MOD_MAIN_BASE + g->get_struct, 4, gmd, handle, pouch, (uint64_t)0x07d8b094) & 1);
    for (int p = 0; ok && p < ARMOR_PARTS; p++) {
        *(volatile int32_t *)(uintptr_t)out = -1;
        ok = (int)(rt_call(c, MOD_MAIN_BASE + g->get_int, 4, gmd, out, handle, (uint64_t)part[p]) & 1);
        slot[p] = *(volatile int32_t *)(uintptr_t)out;
    }
    *c = keep;
    return ok;
}

// The effects of the worn pieces. 0 while one is not read yet.
static int worn_effects(Cpu *c, ArmorEffectList worn[ARMOR_PARTS]) {
    int32_t slot[ARMOR_PARTS];
    int all = 1;
    if (!worn_slots(c, slot)) return 0;
    memset(worn, 0, sizeof *worn * ARMOR_PARTS);
    for (int p = 0; p < ARMOR_PARTS; p++) {
        char name[ARMOR_ACTOR];
        if (slot[p] < 0 || !inv_armor_name(c, slot[p], name)) continue;
        const ArmorEffectList *l = piece(name);
        if (l) worn[p] = *l;
        else all = 0;
    }
    return all;
}

static int list_waits;                   // the list was built without knowing every worn piece

// x19 the inventory's screen, x29 - 0x60 the collected rows: a ring {entries, capacity, first, count}.
static void list_hook(Cpu *c) {
    typedef struct { uint64_t at; int32_t cap, head, n; } Ring;
    typedef struct { int32_t effect, level, meal; uint8_t set_bonus, pad[3]; } Raw;
    Ring *ring = (Ring *)(uintptr_t)(c->x[29] - 0x60);
    if (ring->cap != RING_ROWS || ring->n < 0 || ring->n > RING_ROWS || ring->head < 0 || ring->head >= RING_ROWS || !ring->at) {
        static int said;
        if (!said) said = 1, rt_log("armor effects: the game's list is not as expected (%d %d %d)", ring->cap, ring->head, ring->n);
        return;
    }
    ArmorEffectList worn[ARMOR_PARTS];
    list_waits = !worn_effects(c, worn);
    if (list_waits) return;
    Raw *raw = (Raw *)(uintptr_t)ring->at;
    ArmorEffectEntry in[RING_ROWS], row[ARMOR_EFFECT_ROWS];
    for (int i = 0; i < ring->n; i++) {
        const Raw *r = &raw[(ring->head + i) % RING_ROWS];
        in[i] = (ArmorEffectEntry){r->effect, r->level, r->meal, r->set_bonus};
    }
    int had = ring->n, n = armor_effects_merge(in, had, worn, row), fits = n <= RING_ROWS, own = 0;
    plat_mutex_lock(&lock);
    view.rows = view.above = 0;
    ring->head = 0;
    for (int pass = 0; pass < 2; pass++)                 // the rows the game can show first, so ours follow them
        for (int i = 0; i < n; i++) {
            int native = row[i].set_bonus || armor_effect_native(row[i].effect);
            if (native != !pass) continue;
            if (native && fits) raw[own++] = (Raw){row[i].effect, row[i].level, row[i].meal, row[i].set_bonus, {0}};
            else {
                int level = row[i].set_bonus ? 0 : row[i].level + row[i].meal;
                view.row[view.rows++] = (ArmorEffectRow){(uint8_t)row[i].effect, (uint8_t)(level < 0 ? 0 : level > 3 ? 3 : level),
                                                         row[i].set_bonus};
            }
        }
    view.above = own;
    plat_mutex_unlock(&lock);
    ring->n = own;
    static int told = -1;
    if (told != (n << 8 | own)) rt_log("armor effects: %d in the list, the game had %d and shows %d", n, had, own);
    told = n << 8 | own;
}

// A pane's place: its origin and one unit, in fractions of the picture. map: menu_ui_map.
static int pane_place(uint64_t pane, const float map[4], float at[4], float *alpha) {
    if (pane < 0x10000 || !mem_guest_readable(pane, PANE_MTX + 0x30)) return 0;
    const float *m = (const float *)(uintptr_t)(pane + PANE_MTX);
    if (!(*(const uint8_t *)(uintptr_t)(pane + PANE_FLAGS) & 1)) return 0;
    *alpha = *(const uint8_t *)(uintptr_t)(pane + PANE_ALPHA) / 255.f;
    at[0] = m[3] * map[0] + map[1], at[1] = m[7] * map[2] + map[3];
    at[2] = m[0] * map[0], at[3] = -m[5] * map[2];
    return isfinite(at[0]) && isfinite(at[1]) && at[2] > 0 && at[3] > 0;
}

// The box of a window or banner drawn over the grid (sort banner, action window) while it is visible. base: its
// background pane. Walks the ancestor chain because Pa_ActionWindow_00 hides and fades through N_InOut_00 several
// levels above P_Base_00.
static int cover_box(uint64_t base, const float map[4], float box[4]) {
    float at[4], a;
    if (!pane_place(base, map, at, &a)) return 0;
    uint64_t pane = base;
    for (int up = 0; up < 24 && pane >= 0x10000 && mem_guest_readable(pane, PANE_MTX); up++, pane = ptr(pane + PANE_PARENT)) {
        if (!(*(const uint8_t *)(uintptr_t)(pane + PANE_FLAGS) & 1)) return 0;
        if (*(const uint8_t *)(uintptr_t)(pane + PANE_ALPHA) < 5) return 0;
    }
    const float *size = (const float *)(uintptr_t)(base + PANE_SIZE);
    const float w = size[0] / 2 * at[2], h = size[1] / 2 * at[3];
    if (!(w > 0 && h > 0)) return 0;
    box[0] = at[0] - w, box[1] = at[1] - h, box[2] = at[0] + w, box[3] = at[1] + h;
    return box[2] > 0 && box[0] < 1 && box[3] > 0 && box[1] < 1;
}

static void grid_read(Cpu *c, uint64_t scr, const float map[4], uint64_t focus, uint64_t banner, uint64_t act0, uint64_t act1,
                      uint64_t now, ArmorEffectView *v) {
    static uint64_t last_grid_focus;
    uint64_t holder = ptr(ptr(scr + SCR_BUTTONS) + (uint64_t)GAME->grid_list), grid = holder ? ptr(holder + HOLDER_LIST) : 0;
    int rows = s32(grid + GRID_ROWS), cols = s32(grid + GRID_COLS), pages = s32(grid + GRID_PAGES), per = rows * cols;
    uint64_t list = ptr(grid + GRID_PAGE);
    if (!grid || rows <= 0 || cols <= 0 || per > ARMOR_EFFECT_CELLS || pages <= 0 || pages > PAGES_MAX || !list) return;
    int focused = !focus, action_shown = 0;   // no focus anywhere: it is between two cells while the list scrolls
    float box[4];
    if (banner && v->hides < ARMOR_EFFECT_HIDES && cover_box(banner, map, box)) memcpy(v->hide[v->hides++], box, sizeof box);
    if (act0 && v->hides < ARMOR_EFFECT_HIDES && cover_box(act0, map, box)) memcpy(v->hide[v->hides++], box, sizeof box), action_shown = 1;
    if (act1 && v->hides < ARMOR_EFFECT_HIDES && cover_box(act1, map, box)) memcpy(v->hide[v->hides++], box, sizeof box), action_shown = 1;
    for (int p = 0; p < pages; p++) {
        uint64_t page = ptr(list + 8ull * (uint64_t)p), cells = page ? ptr(page + PAGE_CELLS) : 0;
        int row = page ? s32(page + PAGE_ROW) : -1;
        if (!cells || row < 0 || row > ARMOR_POUCH_SIZE) continue;
        for (int i = 0; i < per; i++) {
            uint64_t btn = ptr(cells + 8ull * (uint64_t)i), lyt = btn ? ptr(btn + BTN_LAYOUT) : 0;
            float at[4], a;
            focused |= btn && btn == focus;
            if (!lyt || !pane_place(ptr(lyt + LYT_ROOT), map, at, &a) || a <= 0) continue;
            if (at[1] < -.1f || at[1] > 1.1f || v->cells >= ARMOR_EFFECT_CELLS) continue;
            char name[ARMOR_ACTOR];
            const ArmorEffectList *l = inv_armor_name(c, row * per + i, name) ? piece(name) : NULL;
            if (!l || l->n <= l->primary) continue;
            ArmorEffectCell *cell = &v->cell[v->cells++];
            *cell = (ArmorEffectCell){.x = at[0], .y = at[1], .ux = at[2], .uy = at[3], .alpha = a, .n = l->n, .shown = l->primary};
            memcpy(cell->effect, l->effect, sizeof cell->effect);
        }
    }
    if (focused || action_shown) last_grid_focus = now;
    // Keep the uncovered cells' icons steady while the Equip/Cancel action window is open over part of the grid, and
    // bridge brief focus-transition gaps without blinking the grid off.
    v->cell_alpha = (focused || action_shown || (last_grid_focus && now - last_grid_focus < 150000000ull)) ? 1.f : 0.f;
}

static void frame_hook(Cpu *c) {
    static uint64_t scr, bonus, banner, act0, act1;
    static ArmorEffectView v;
    static int ahead;                    // the pouch slot whose piece is asked for next
    uint64_t now = plat_now_ns(), pm = ptr(MOD_MAIN_BASE + GAME->pouch_mgr);
    if (!mem_guest_readable(c->x[19], SCR_SHOWN_FRAMES + 4)) return;
    if (scr != c->x[19] || !bonus) {
        scr = c->x[19], ahead = 0;
        bonus = menu_ui_find(scr, NULL, "A_Bonus_00");
        banner = menu_ui_find(scr, "Pa_SortWindow_00", "P_Base_01");
        act0 = menu_ui_find(scr, "Pa_ActionWindow_00", "P_Base_00");
        act1 = menu_ui_find(scr, "Pa_ActionWindow_00", "P_Base_01");
    }
    if (list_waits) {
        ArmorEffectList worn[ARMOR_PARTS];
        if (worn_effects(c, worn)) list_waits = 0, *(volatile int32_t *)(uintptr_t)(scr + SCR_SHOWN_FRAMES) = 0;
    }
    char on[48];
    uint64_t node = 0;
    float map[4], at[4], alpha;
    memset(&v, 0, sizeof v);
    if (*(const uint8_t *)(uintptr_t)(scr + SCR_STATE) != STATE_OPEN || !menu_ui_map(scr, map)) {
        atomic_store(&view_ns, 0);
        return;
    }
    // While the list scrolls nothing has the focus, for as long as the button is held: the icons follow the cells then too.
    if (menu_ui_focus(on, sizeof on, &node) && strcmp(on, "Pouch_00")) {
        atomic_store(&view_ns, 0);
        return;
    }
    if (s32(pm + POUCH_TAB) == TAB_ARMOR) {
        for (int i = 0; i < 8 && ahead < ARMOR_POUCH_SIZE; i++, ahead++) {   // so the icons are there when the list moves
            char name[ARMOR_ACTOR];
            if (inv_armor_name(c, ahead, name)) piece(name);
        }
        if (!inv_armor_rows()) grid_read(c, scr, map, node ? ptr(node + NODE_BUTTON) : 0, banner, act0, act1, now, &v);
    }
    // the grid's window in the layout: below the tabs, above the key hints
    v.clip[0] = -960 * map[0] + map[1], v.clip[1] = 420 * map[2] + map[3], v.clip[2] = map[1], v.clip[3] = -468 * map[2] + map[3];
    if (pane_place(bonus, map, at, &alpha)) {
        enum { FIRST_X = 15, FIRST_Y = 112 };            // the first row's icon, from the list's own origin
        v.x = at[0] + FIRST_X * at[2], v.y = at[1] - FIRST_Y * at[3], v.ux = at[2], v.uy = at[3];
        v.row_alpha = alpha;
    }
    plat_mutex_lock(&lock);
    v.rows = view.rows, v.above = view.above;
    memcpy(v.row, view.row, sizeof v.row);
    view = v;
    plat_mutex_unlock(&lock);
    atomic_store(&view_scr, scr);
    if (v.rows || v.cells) atomic_store(&view_ns, now);
    else atomic_store(&view_ns, 0);
}

// The inventory's update can stand still for a quarter of a second while new pieces load, so the last view holds for half
// a second. It also ends with the last update before the screen closes, so the screen's own state is asked here.
int armor_effects_live(void) {
    uint64_t at = atomic_load(&view_ns), scr = atomic_load(&view_scr);
    return at && plat_now_ns() - at < 500000000ull && mem_guest_readable(scr + SCR_STATE, 1) &&
           *(const volatile uint8_t *)(uintptr_t)(scr + SCR_STATE) == STATE_OPEN;
}

void armor_effects_view(ArmorEffectView *out) {
    plat_mutex_lock(&lock);
    *out = view;
    plat_mutex_unlock(&lock);
}

// Named by their place in both versions' patch pages (recomp/patches.py, @call)
void f_700472bd80(Cpu *c) { list_hook(c); }
void f_7003adfd80(Cpu *c) { list_hook(c); }
void f_700472bd90(Cpu *c) { frame_hook(c); }
void f_7003adfd90(Cpu *c) { frame_hook(c); }

__attribute__((constructor)) static void armor_effects_register(void) {
    if (rt_game_version != 121 && rt_game_version != 143) return;
    int late = rt_game_version == 143;
    rt_register_host(RT_PATCH_PAGE + 0xd80, late ? f_7003adfd80 : f_700472bd80);
    rt_register_host(RT_PATCH_PAGE + 0xd90, late ? f_7003adfd90 : f_700472bd90);
}
