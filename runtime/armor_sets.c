// Armor sets for TotK 1.2.1 and 1.4.3 (TOTK_ARMOR_SETS, menu Inventory+ > Armor; off by default, switched live).
// The idea of armour sets in the port comes from TakeyaSaito's Armor Sets mod; this is our own implementation.
//
// What Link wears (head, body, legs) is saved as one of ARMOR_SETS sets. The first ARMOR_QUICK are the quick sets, put
// on again with one key or controller combo (TOTK_ARMOR_NEXT_KEY / _PAD, input.c), which steps to the next saved quick
// set; the rest are worn from the menu, which also moves sets up and down the list; TOTK_ARMOR_BACK_KEY / _PAD puts back the
// outfit worn before the last change, so pressing it twice swaps between two outfits. A set can go on by itself in a
// situation: in the Depths (below DEPTHS_Y), where it is too cold or too hot for Link without protection, or at night
// (NIGHT_FROM to NIGHT_TO); the outfit before comes back when the situation ends, unless the player changed clothes
// in between. The menu (ui/menu.cpp) saves, names, wears and clears sets; the overlay lists them with their
// defense, effects and set bonus (armor_data.c) and marks pieces no longer in the inventory.
//
// Sets are stored by actor name in <profile>/armor-sets.txt, one line a set:
//   <n> <head> <upper> <lower> <auto> <name...>   ("." an empty part or no name; auto: never, depths, cold, hot, night)
// The profile is the player's: TotK keeps one playthrough per user, its save slots being snapshots of it, so the sets
// go with the profile rather than a slot.
//
// Everything that reads or writes the game's data runs once a frame on the game's main thread, between frames: the
// patch set armor_sets turns the sead main loop's `mov x0, x19` (1.4.3 main+0xb9e5fc, 1.2.1 main+0x2a27f44) into a
// call to host_frame on the patch page +0xe60. Other threads (keys, menu) leave requests in atomics it takes.
//
// Game facts (1.4.3; the same offsets on 1.2.1, with the addresses of g121):
// - The pouch manager [pouch_mgr]: +0x188 the pouch copy in use (0 or 1), the armour pouch's GameData handle at
//   +8 + copy * 0xc0 + 0x40, +0x480 the player's EquipmentUser. GameData manager [[gmd_slot]].
// - In the armour pouch, struct 0x07d8b094 holds what is worn: an int each for head 0x05777012, upper 0xedb97ebf and
//   lower 0xeecbbe92, an index into the armour list 0x4290322e (each entry's Name 0x25efa387), -1 for nothing.
// - The armour list's length is the save data's: 150 in the game's GameDataList, longer when a mod changes it (ZGW's
//   has 600). The element read checks the index against the array's own count and fails past the end (1.2.1
//   main+0x942fe8), so the list is read until the first failed read.
// - A GameData write (set_int) is queued and lands a frame or so later; EquipmentUser re-read (eu_reread, with 9, 10 or
//   11 for head, upper or lower) then changes the model and the effects, as the inventory does when a piece is chosen.
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "armor_dye.h"
#include "armor_preview.h"
#include "armor_sets.h"
#include "inv_cam.h"
#include "cfg.h"
#include "fuse_hide.h"
#include "host.h"
#include "input.h"
#include "layout.h"
#include "mods.h"
#include "platform/platform.h"
#include "spawner.h"
#include "ui_text.h"

#if __has_include("patches.h")
#include "patches.h"
#endif

#ifdef RT_PATCH_PAGE

#define LIST_MAX 2048       // the longest armour list read (the game's has 150 entries, ZGW's 600)
#define SETTLE_FRAMES 10    // from reading a worn costume again until other pieces go on over it
#define WAIT_FRAMES 60      // a queued write that has not landed by then is given up
#define DEPTHS_Y -250.f     // below this height Link is in the Depths (their ground lies between y -1898 and -296;
                            // the surface's lowest placements sit near y 44: runtime/map_travel.c stamp_height)
#define AUTO_HOLD_NS 2000000000ull   // a situation counts after it has held, or ended, this long
#define NIGHT_FROM (21 * 3600)       // night, in the game's seconds since midnight: 21:00 to 5:00
#define NIGHT_TO (5 * 3600)

static const uint32_t part_hash[ARMOR_PARTS] = {0x05777012, 0xedb97ebf, 0xeecbbe92};

// The game's functions and data, per version. Both were mapped by the same code around each use (the GameData calls
// of runtime/map_travel.c, m1_wear.c and inv_cam.c, whose addresses these share where they overlap).
static const struct ArmorGame {
    uint64_t pouch_mgr, gmd_slot, get_struct, get_int, element, get_string, set_int, eu_reread, equip, get_enum;
    uint64_t world_slot;   // the world manager pointer (runtime/world_env.c): +0x98 its time manager
    uint64_t root, get_bool, set_enum, set_bool;   // armor_dye.c: a struct by its full name, and a value's other accessors
    int temp_base, temp_value, cold_off, heat_off;   // the temperature site's registers and fields (host_temperature)
    int grid_list;         // the inventory's item grid: its list's holder (inventory_repaint)
    uint64_t set_string;   // set_string(mgr, char **value, handle, hash): queued (hood_step)
} g143 = {
    0x3a81678,   // pouch_mgr: the pouch manager pointer
    0x395dff0,   // gmd_slot: the GameData manager pointer
    0x016fac0,   // get_struct(mgr, out, handle, hash): a struct member
    0x019f9d4,   // get_int(mgr, out, handle, hash)
    0x0282ed8,   // element(mgr, out, handle, hash, index): an element of a struct array
    0x06e8e88,   // get_string(mgr, out, handle, hash)
    0x016fdcc,   // set_int(mgr, value, handle, hash): queued
    0x0c4a5f4,   // eu_reread(EquipmentUser, slot): put on what GameData says for that slot
    0x0c48ac0,   // equip(EquipmentUser, slot, SafeString name, dye, 0, 1): put an actor on (armor_preview.c)
    0x0735698,   // get_enum(mgr, out, handle, hash): the hash of the value's name
    0x3a83968,   // world_slot
    0x03cffe8,   // root(mgr, out, hash)
    0x01b02f8,   // get_bool(mgr, out, handle, hash)
    0x0170210,   // set_enum(mgr, hash of the value's name, handle, hash): queued
    0x0923d20,   // set_bool(mgr, value, handle, hash): queued
    26, 24, 0xa68, 0xa6c,
    0xa8,
    0x0282280,   // set_string
}, g121 = {
    0x46cbc98, 0x462e3d8, 0x080e6c4, 0x0882864, 0x0942fe8, 0x0d44600, 0x080eb0c, 0x117e3dc,
    0x067d1a4, 0x0bad788,
    0x46cdf78, 0x0ddbb04, 0x092a3e4, 0x080f2f0, 0x07ab63c, 20, 8, 0xa20, 0xa24,
    0xa0,
    0x0c12e4c,
};
static const struct ArmorGame *game;
#define G(a) (MOD_MAIN_BASE + (a))

// ---- shared state: the sets and what the main thread last saw, under lock
static PlatMutex lock = PLAT_MUTEX_INIT;
static ArmorState state = {.current = -1, .last = -1};
static int loaded;
static char sets_path[1024];

// requests for the main thread
static ArmorPouch pouch;
static char selected[ARMOR_PARTS][ARMOR_ACTOR];
static _Atomic int pending_row;

void armor_pouch_wear(const char names[ARMOR_PARTS][ARMOR_ACTOR]) {
    plat_mutex_lock(&lock);
    memcpy(selected, names, sizeof selected);
    atomic_store(&pending_row, 1);
    plat_mutex_unlock(&lock);
}
static int pouch_ready;
// The shared outfit to put on, and the pieces armor_sets_owned asks about, under lock
static struct { char names[ARMOR_PARTS][ARMOR_ACTOR]; int dye[ARMOR_PARTS], look[ARMOR_LOOKS]; } outfit;
static _Atomic int pending_outfit;
static struct { char names[ARMOR_PARTS][ARMOR_ACTOR]; int owned[ARMOR_PARTS], known; } asked;
static _Atomic int browser, sets_enabled;
static _Atomic int want_pins, want_pins_save, want_next, want_back, want_refresh = 1;
static _Atomic int want_wear = -1, want_save = -1;
static _Atomic uint64_t want_hood;   // plat_now_ns of the hood key's press, 0 for none
static _Atomic int want_hood_up = -1;   // -1 the other way, else 1 up, 0 down
static _Atomic uint64_t shown_ns;

static const char *const auto_word[ARMOR_AUTO_COUNT] = {"never", "depths", "cold", "hot", "night"};

static void derive_locked(void);

// ---- the hood: the Hylian Hood, raised and lowered
//
// The game has a second actor for each upgrade level of the Hylian Hood, with the hood down. Cece in Hateno's clothes shop
// turns one into the other (pouchcontent ConversionParam, ConversionTargetActor, both ways). These five pairs are all
// there are, in 1.2.1 and in ZGW. The actors with _B behind their name are something else: the same piece cut for a
// collar, which the game picks by itself (ArmorParam HeadSwapActor). The swap writes the other actor's name into the
// armour list entry, so the entry and its place stay. The names are constants, so the queued write can keep a pointer.
static const char *const hoods[][2] = {   // raised, lowered
    {"Armor_001_Head", "Armor_1152_Head"}, {"Armor_002_Head", "Armor_1153_Head"}, {"Armor_003_Head", "Armor_1154_Head"},
    {"Armor_004_Head", "Armor_1155_Head"}, {"Armor_015_Head", "Armor_1156_Head"},
};

// The same hood the other way, NULL for other headgear
static const char *hood_partner(const char *actor) {
    for (size_t i = 0; i < sizeof hoods / sizeof *hoods; i++)
        for (int s = 0; s < 2; s++)
            if (!strcmp(hoods[i][s], actor)) return hoods[i][!s];
    return NULL;
}

static int hood_raised(const char *actor) {
    for (size_t i = 0; i < sizeof hoods / sizeof *hoods; i++)
        if (!strcmp(hoods[i][0], actor)) return 1;
    return 0;
}

// Whether two names are the same piece: a set saved with the hood up is still worn with it down
static int same_piece(const char *a, const char *b) {
    if (!strcmp(a, b)) return 1;
    const char *p = hood_partner(a);
    return p && !strcmp(p, b);
}

static void sets_load_locked(void) {
    if (loaded) return;
    loaded = 1;
    snprintf(sets_path, sizeof sets_path, "%s/armor-sets.txt", rt_config()->profile);
    FILE *f = fopen(sets_path, "r");
    if (!f) return;
    char line[512];
    int n = 0;
    while (fgets(line, sizeof line, f)) {
        char part[ARMOR_PARTS][ARMOR_ACTOR], when[16];
        int d, used = 0;
        if (line[0] == '#' || sscanf(line, "%d %63s %63s %63s %15s %n", &d, part[0], part[1], part[2], when, &used) < 5 ||
            d < 1 || d > ARMOR_SETS)
            continue;
        ArmorSet *s = &state.sets[d - 1].set;
        for (int p = 0; p < ARMOR_PARTS; p++) snprintf(s->actor[p], ARMOR_ACTOR, "%s", strcmp(part[p], ".") ? part[p] : "");
        s->automatic = ARMOR_AUTO_NEVER;
        for (int a = 0; a < ARMOR_AUTO_COUNT; a++)
            if (!strcmp(when, auto_word[a])) s->automatic = a;
        char *name = used ? line + used : line + strlen(line);
        name[strcspn(name, "\r\n")] = 0;
        snprintf(s->name, sizeof s->name, "%s", strcmp(name, ".") ? name : "");
        n++;
    }
    fclose(f);
    derive_locked();
    rt_log("armor sets: %d sets read from %s", n, sets_path);
}

static void sets_store_locked(void) {
    FILE *f = fopen(sets_path, "w");
    if (!f) {
        rt_log("armor sets: cannot write %s", sets_path);
        return;
    }
    fprintf(f, "# Armor sets (TotK Recomp): <set> <head> <upper> <lower> <wear automatically> <name>; . is empty\n");
    for (int d = 0; d < ARMOR_SETS; d++) {
        const ArmorSet *s = &state.sets[d].set;
        if (!s->actor[0][0] && !s->actor[1][0] && !s->actor[2][0]) continue;
        fprintf(f, "%d", d + 1);
        for (int p = 0; p < ARMOR_PARTS; p++) fprintf(f, " %s", s->actor[p][0] ? s->actor[p] : ".");
        fprintf(f, " %s %s\n", auto_word[s->automatic], s->name[0] ? s->name : ".");
    }
    fclose(f);
}

// used, worn and current follow the sets and what Link wears
static void derive_locked(void) {
    state.current = -1;
    for (int d = 0; d < ARMOR_SETS; d++) {
        ArmorSetState *ss = &state.sets[d];
        ss->used = ss->worn = 0;
        int match = 1;
        for (int p = 0; p < ARMOR_PARTS; p++) {
            if (!ss->set.actor[p][0]) continue;
            ss->used = 1;
            if (!same_piece(ss->set.actor[p], state.worn[p])) match = 0;
        }
        ss->worn = ss->used && match && state.known;
        if (ss->worn && state.current < 0) state.current = d;
    }
}

// The game files' data of every piece a set names, read once on a thread of its own so that the menu and the
// overlay find it ready (armor_data.c reads packs and the message file).
static void prefetch(void *arg) {
    (void)arg;
    ArmorState st;
    armor_sets_state(&st);
    ArmorPiece pc;
    for (int d = 0; d < ARMOR_SETS; d++)
        for (int p = 0; p < ARMOR_PARTS; p++)
            if (st.sets[d].set.actor[p][0]) armor_piece(st.sets[d].set.actor[p], &pc);
}

static void prefetch_start(void) { plat_thread_spawn(prefetch, NULL, "armor-sets data", 0); }

int armor_hood_available(void) { return game && rt_patch_set("armor_sets") >= 0; }

// A key or a combo is set for the hood
static int armor_hood_bound(void) {
    const char *key = cfg_value("TOTK_HOOD_KEY"), *pad = cfg_value("TOTK_HOOD_PAD");
    return mods_code_patch_on(MOD_PATCH_AUTO_HOOD) || (*key && strcasecmp(key, "none")) || (*pad && strcasecmp(pad, "none"));
}

void armor_hood_request(void) {
    if (!armor_hood_available()) return;
    atomic_store(&want_hood_up, -1);
    atomic_store(&want_hood, plat_now_ns());
}

void armor_hood_put(int up) {
    if (!armor_hood_available()) return;
    atomic_store(&want_hood_up, up != 0);
    atomic_store(&want_hood, plat_now_ns());
}

// ---- the setting: the patch set follows it
int armor_sets_live(void) {
    if (!game) return 0;
    static _Atomic unsigned seen = ~0u;
    static _Atomic int on = -1;
    unsigned v = cfg_version();
    // While the inventory's Link still has a preview on, the hook stays to take it off (armor_preview.c).
    static _Atomic int previewed;
    int holds_preview = armor_preview_held();
    int dyes = armor_dye_used() && cfg_bool("TOTK_INVENTORY_PLUS");   // the menu's dye rows were shown (armor_dye.c)
    if (atomic_exchange(&previewed, holds_preview | dyes << 1) != (holds_preview | dyes << 1)) atomic_store(&seen, ~v);
    // The hidden fuses run from the same site, also with all of the armour's features off, until all are shown again
    static _Atomic int hook = -1, fuse_held;
    int holds_fuse = fuse_hide_held() | spawner_gives() << 1;   // and the spawner's armor (spawner.c spawner_frame)
    static _Atomic int hood_seen;
    int hood = atomic_load(&want_hood) != 0;   // the hood key was pressed; the hook stays until it is answered
    if (atomic_exchange(&hood_seen, hood) != hood) atomic_store(&seen, ~v);
    if (atomic_exchange(&fuse_held, holds_fuse) != holds_fuse) atomic_store(&seen, ~v);
    if (atomic_exchange(&seen, v) != v) {
        int browse = cfg_bool("TOTK_ARMOR_BROWSER");
        int sets = cfg_bool("TOTK_ARMOR_SETS");
        int now = sets || browse || cfg_bool("TOTK_ARMOR_PREVIEW") || holds_preview || dyes;
        atomic_store(&sets_enabled, sets);
        if (atomic_exchange(&browser, browse) != browse) {
            plat_mutex_lock(&lock);
            pouch_ready = 0;
            plat_mutex_unlock(&lock);
            if (browse) armor_sets_refresh();
        }
        int run = now || holds_fuse || fuse_hide_wanted() || hood || armor_hood_bound();
        if (atomic_exchange(&hook, run) != run) {
            rt_patch_switch(rt_patch_set("armor_sets"), run);
            rt_log("armor pouch hook: %s", run ? "on" : "off");
        }
        if (atomic_exchange(&on, now) != now) {
            if (now) {
                plat_mutex_lock(&lock);
                sets_load_locked();
                plat_mutex_unlock(&lock);
                prefetch_start();
            }
        }
    }
    return atomic_load(&sets_enabled);
}

const char *armor_profile(void) { return rt_config()->profile; }

int armor_pouch_snapshot(ArmorPouch *out) {
    plat_mutex_lock(&lock);
    int ready = pouch_ready;
    if (ready) *out = pouch;
    plat_mutex_unlock(&lock);
    return ready;
}

// ---- requests, from any thread
void armor_sets_state(ArmorState *out) {
    plat_mutex_lock(&lock);
    sets_load_locked();
    *out = state;
    plat_mutex_unlock(&lock);
}

void armor_sets_refresh(void) { atomic_store(&want_refresh, 1); }

void armor_sets_outfit(const char names[ARMOR_PARTS][ARMOR_ACTOR], const int dye[ARMOR_PARTS], const int look[ARMOR_LOOKS]) {
    plat_mutex_lock(&lock);
    memcpy(outfit.names, names, sizeof outfit.names);
    memcpy(outfit.dye, dye, sizeof outfit.dye), memcpy(outfit.look, look, sizeof outfit.look);
    atomic_store(&pending_outfit, 1);
    plat_mutex_unlock(&lock);
}

int armor_sets_owned(const char names[ARMOR_PARTS][ARMOR_ACTOR], int owned[ARMOR_PARTS]) {
    plat_mutex_lock(&lock);
    if (memcmp(asked.names, names, sizeof asked.names)) {
        memcpy(asked.names, names, sizeof asked.names);
        asked.known = 0;
        atomic_store(&want_refresh, 1);
    }
    int known = asked.known;
    memcpy(owned, asked.owned, sizeof asked.owned);
    plat_mutex_unlock(&lock);
    return known;
}
void armor_sets_pins(void) { atomic_store(&want_pins, 1); }
void armor_sets_pins_save(void) { atomic_store(&want_pins_save, 1); }
uint64_t armor_sets_shown_ns(void) { return atomic_load(&shown_ns); }

void armor_sets_hotkey(int back) {
    if (!armor_sets_live()) return;
    atomic_store(back ? &want_back : &want_next, 1);
}

void armor_sets_wear(int set) {
    if (set >= 0 && set < ARMOR_SETS) atomic_store(&want_wear, set);
}

void armor_sets_save(int set) {
    if (set >= 0 && set < ARMOR_SETS) atomic_store(&want_save, set);
}

void armor_sets_clear(int set) {
    if (set < 0 || set >= ARMOR_SETS) return;
    plat_mutex_lock(&lock);
    sets_load_locked();
    memset(&state.sets[set].set, 0, sizeof state.sets[set].set);
    derive_locked();
    sets_store_locked();
    plat_mutex_unlock(&lock);
    rt_log("armor sets: set %d cleared", set + 1);
}

void armor_sets_name(int set, const char *utf8) {
    if (set < 0 || set >= ARMOR_SETS) return;
    plat_mutex_lock(&lock);
    sets_load_locked();
    snprintf(state.sets[set].set.name, ARMOR_TEXT, "%s", utf8 ? utf8 : "");
    sets_store_locked();
    plat_mutex_unlock(&lock);
}

void armor_sets_auto(int set, int when) {
    if (set < 0 || set >= ARMOR_SETS || when < 0 || when >= ARMOR_AUTO_COUNT) return;
    plat_mutex_lock(&lock);
    sets_load_locked();
    state.sets[set].set.automatic = when;
    sets_store_locked();
    plat_mutex_unlock(&lock);
}

void armor_sets_title(const ArmorState *st, int i, char *out, size_t cap) {
    const ArmorSet *s = &st->sets[i].set;
    if (s->name[0]) {
        snprintf(out, cap, "%s", s->name);
        return;
    }
    ArmorPiece pc[ARMOR_PARTS];
    int same = 1;
    for (int p = 0; p < ARMOR_PARTS; p++) {
        if (!s->actor[p][0] || !armor_piece(s->actor[p], &pc[p]) || !pc[p].series[0] ||
            (p && strcmp(pc[p].series, pc[0].series)))
            same = 0;
    }
    if (same) snprintf(out, cap, "%s", pc[ARMOR_UPPER].name);
    else snprintf(out, cap, menu_text(UI_MENU_ARMOR_SET_FMT), i + 1);
}

// ---- the main thread's half: nothing below runs on another thread
typedef struct { uint64_t mgr, pouch, eu; } Ctx;
static _Alignas(16) uint8_t scratch[0x100];   // guest addresses are host addresses
static struct { int active, frames, settle, pins, want[ARMOR_PARTS], need[ARMOR_PARTS]; } job;
static char back[ARMOR_PARTS][ARMOR_ACTOR];   // the outfit before the last change (armor_sets_hotkey back)
static int have_back;
static struct {
    int in, set;                          // the situation in force (settled; ARMOR_AUTO_NEVER none), the set put on for it
    int seen;                             // the situation last read, waiting to hold AUTO_HOLD_NS
    int landing;                          // the set is going on: `after` is read once it has landed
    uint64_t since;                       // when `seen` was first read
    char before[ARMOR_PARTS][ARMOR_ACTOR];   // the outfit before the first set put on
    char after[ARMOR_PARTS][ARMOR_ACTOR];    // what the set left on, read from the game: a costume empties other parts
} place = {.in = ARMOR_AUTO_NEVER, .set = -1, .seen = ARMOR_AUTO_NEVER};

#define SCRATCH ((uint64_t)(uintptr_t)scratch)

static int ctx_get(Cpu *c, Ctx *x) {
    uint64_t pm = LD64(G(game->pouch_mgr)), gs = LD64(G(game->gmd_slot));
    if (!pm || !gs) return 0;
    x->mgr = LD64(gs);
    x->eu = LD64(pm + 0x480);
    uint32_t copy = LD32(pm + 0x188);
    x->pouch = pm + 8 + (copy < 2 ? copy : 0) * 0xc0 + 0x40;
    if (!x->mgr || !x->eu) return 0;
    memset(scratch, 0, 0x10);   // scratch+0x00: the worn struct's handle
    return (int)(rt_call(c, G(game->get_struct), 4, x->mgr, SCRATCH, x->pouch, (uint64_t)0x07d8b094) & 1);
}

static int worn_index(Cpu *c, const Ctx *x, int part, int32_t *out) {
    ST32(SCRATCH + 0x10, 0xffffffff);
    if (!(rt_call(c, G(game->get_int), 4, x->mgr, SCRATCH + 0x10, SCRATCH, (uint64_t)part_hash[part]) & 1)) return 0;
    *out = (int32_t)LD32(SCRATCH + 0x10);
    return 1;
}

// The actor name of armour list entry i, "" when the entry is empty. 0 when i is past the list's end.
static int list_name(Cpu *c, const Ctx *x, int i, char out[ARMOR_ACTOR]) {
    out[0] = 0;
    memset(scratch + 0x20, 0, 0x40);
    if (!(rt_call(c, G(game->element), 5, x->mgr, SCRATCH + 0x20, x->pouch, (uint64_t)0x4290322e, (uint64_t)i) & 1))
        return 0;
    if (!(rt_call(c, G(game->get_string), 4, x->mgr, SCRATCH + 0x40, SCRATCH + 0x20, (uint64_t)0x25efa387) & 1))
        return 1;
    const char *s = (const char *)(uintptr_t)LD64(SCRATCH + 0x40);
    if (s && *s) snprintf(out, ARMOR_ACTOR, "%s", s);
    return 1;
}

static char list[LIST_MAX][ARMOR_ACTOR];   // the armour list as last read
static int list_len;                        // its entries: up to the first index the game refuses

static void list_read(Cpu *c, const Ctx *x) {
    uint64_t t0 = plat_now_ns();
    int n = 0;
    while (n < LIST_MAX && list_name(c, x, n, list[n])) n++;
    if (n != list_len)
        rt_log("armor sets: the armour list has %d entries (read in %.2f ms)", n, (plat_now_ns() - t0) / 1e6);
    list_len = n;
}

static int list_find(const char *actor) {
    for (int i = 0; actor[0] && i < list_len; i++)
        if (!strcmp(list[i], actor)) return i;
    const char *partner = hood_partner(actor);   // the same piece with its hood the other way
    for (int i = 0; partner && i < list_len; i++)
        if (!strcmp(list[i], partner)) return i;
    return -1;
}

// What Link wears into state.worn, and which set pieces the inventory still has.
static void look(Cpu *c, const Ctx *x, int whole_list) {
    int was_len = list_len;
    if (whole_list) list_read(c, x);
    char worn[ARMOR_PARTS][ARMOR_ACTOR] = {{0}};
    int32_t at[ARMOR_PARTS] = {-1, -1, -1};
    for (int p = 0; p < ARMOR_PARTS; p++) {
        int32_t i;
        if (worn_index(c, x, p, &i) && i >= 0 && i < (whole_list ? list_len : LIST_MAX)) {
            if (!whole_list) list_name(c, x, i, list[i]);
            snprintf(worn[p], ARMOR_ACTOR, "%s", list[i]);
            at[p] = i;
        }
    }
    static int32_t told[ARMOR_PARTS] = {-2, -2, -2};
    if (memcmp(told, at, sizeof at) || (whole_list && list_len != was_len))
        rt_log("armor sets: worn %s (entry %d), %s (%d), %s (%d)", worn[0], at[0], worn[1], at[1], worn[2], at[2]);
    memcpy(told, at, sizeof told);
    plat_mutex_lock(&lock);
    memcpy(state.worn, worn, sizeof worn);
    memcpy(pouch.worn, worn, sizeof worn);
    state.known = 1;
    if (whole_list && atomic_load(&browser)) {
        pouch.capacity = list_len;
        pouch.count = 0;
        for (int i = 0; i < list_len && pouch.count < ARMOR_POUCH_SIZE; i++)
            if (list[i][0]) memcpy(pouch.actor[pouch.count++], list[i], ARMOR_ACTOR);
        pouch_ready = 1;
    }
    if (whole_list)
        for (int d = 0; d < ARMOR_SETS; d++)
            for (int p = 0; p < ARMOR_PARTS; p++)
                state.sets[d].owned[p] = state.sets[d].set.actor[p][0] && list_find(state.sets[d].set.actor[p]) >= 0;
    if (whole_list) {
        for (int p = 0; p < ARMOR_PARTS; p++) asked.owned[p] = asked.names[p][0] && list_find(asked.names[p]) >= 0;
        asked.known = 1;
    }
    derive_locked();
    plat_mutex_unlock(&lock);
}

static void put_index(Cpu *c, const Ctx *x, int part, int32_t i) {
    rt_call(c, G(game->set_int), 4, x->mgr, (uint64_t)(uint32_t)i, SCRATCH, (uint64_t)part_hash[part]);
}

// Dresses Link in what GameData says for the part. 1 when that piece is a costume, which dresses all three parts: the
// game marks it in the component's flags for the frame.
static int reread(Cpu *c, const Ctx *x, int part) {
    _Atomic uint64_t *flags = (_Atomic uint64_t *)(uintptr_t)(x->eu + EU_FLAGS);
    atomic_fetch_and(flags, ~EU_COSTUME);
    rt_call(c, G(game->eu_reread), 2, x->eu, (uint64_t)(9 + part));
    return (atomic_load(flags) & EU_COSTUME) != 0;
}

// Costumes follow the inventory's own rule: a costume leaves the other two parts empty in GameData, and any other piece
// takes a worn costume off.
//
// Puts the named pieces on; the outfit before becomes the one "back" returns to. A part named "" stays as it is, or is
// taken off when the names are a whole outfit to return to (whole). 1 when anything changed.
static int wear_missing;   // pieces the last wear() did not find in the inventory
static int wear(Cpu *c, const Ctx *x, char names[ARMOR_PARTS][ARMOR_ACTOR], const int entry[ARMOR_PARTS], int whole,
                const char *what) {
    char before[ARMOR_PARTS][ARMOR_ACTOR];
    look(c, x, 1);
    plat_mutex_lock(&lock);
    memcpy(before, state.worn, sizeof before);
    plat_mutex_unlock(&lock);
    int needs = 0, costume = -1;
    wear_missing = 0;
    int32_t at[ARMOR_PARTS] = {-1, -1, -1};
    for (int p = 0; p < ARMOR_PARTS; p++) {
        job.need[p] = 0;
        int32_t cur;
        if (!worn_index(c, x, p, &cur)) continue;
        at[p] = cur;
        int want = -1;
        if (!names[p][0]) {
            if (!whole) continue;
        } else {
            want = entry && entry[p] >= 0 && entry[p] < list_len && !strcmp(list[entry[p]], names[p]) ? entry[p] : list_find(names[p]);
            if (want < 0) {
                rt_log("armor sets: %s is not in the inventory; that part stays", names[p]);
                wear_missing++;
                continue;
            }
        }
        if (want != cur) job.need[p] = 1, job.want[p] = want, needs++;
    }
    int change = needs > 0;
    job.settle = 0;
    // A costume comes off: every part is dressed anew. Asked before the writes, since a costume whose own slot was
    // written is no longer told from another piece. Every worn part is asked: a save made with 1.7.3 can hold a costume
    // next to other pieces.
    for (int p = 0; p < ARMOR_PARTS && change && needs < ARMOR_PARTS && costume < 0; p++)
        if (at[p] >= 0 && reread(c, x, p)) costume = p;
    if (costume >= 0) {
        rt_log("armor sets: %s is a costume and comes off", before[costume]);
        if (!job.need[costume]) at[costume] = -1;
        for (int p = 0; p < ARMOR_PARTS; p++)
            if (!job.need[p]) job.need[p] = 1, job.want[p] = at[p];
        job.settle = SETTLE_FRAMES;   // its pieces land before the others go on over them
    }
    for (int p = 0; p < ARMOR_PARTS; p++)
        if (job.need[p]) put_index(c, x, p, job.want[p]);
    job.active = change, job.frames = 0;
    if (change) {
        memcpy(back, before, sizeof back);
        have_back = 1;
        input_rumble(0, 0x5000, 90);
    }
    rt_log("armor sets: %s %s", what, change ? "put on" : "already worn (or not in the inventory)");
    atomic_store(&shown_ns, plat_now_ns());
    return change;
}

// What Link wears now is what the situation's set left on (place_step compares with it when the situation ends).
static void place_landed(void) {
    if (!place.landing) return;
    place.landing = 0;
    plat_mutex_lock(&lock);
    memcpy(place.after, state.worn, sizeof place.after);
    plat_mutex_unlock(&lock);
}

// The open inventory shows the change: the blue marks of worn pieces in the item grid and the effect list beside it. The
// game brings both up to date itself after its own Equip, by code that starts from the pressed button. Both have a
// state that says "do it again", which its screen (layout Pouch_00) looks at every frame (1.2.1 main+0x1b0db40, 1.4.3
// main+0x216fd7c):
// - +0x258 counts the frames the effect list was built since the last change, up to 30; the game's Equip sets it to 0.
// - +0x1e0 the grid, its list below that. The list moves its pages of cells as the player scrolls and fills a page
//   when the page's row number differs from the wanted one, once its flag at +0xc0 asks for it. A page without a number
//   (PAGE_EMPTY) is filled without being cleared first, which is what lets go of the cursor.
#define PAGE_EMPTY 0x7fffffff
static void inventory_repaint(void) {
    enum { SCR_GRID = 0x1e0, SCR_EFFECT_FRAMES = 0x258, HOLDER_LIST = 0x38, LIST_PAGES = 0x58, LIST_PAGE = 0x60,
           LIST_FILL = 0xc0, PAGE_ROW = 0x38, POUCH_TAB = 0x18c, TAB_SYSTEM = 8, PAGES_MAX = 32 };
    uint64_t scr = menu_ui_screen("Pouch_00"), pm = LD64(G(game->pouch_mgr));
    if (!scr || !pm || !mem_guest_readable(pm + POUCH_TAB, 4) || !mem_guest_readable(scr + SCR_EFFECT_FRAMES, 4)) return;
    *(volatile int32_t *)(uintptr_t)(scr + SCR_EFFECT_FRAMES) = 0;
    if (LD32(pm + POUCH_TAB) >= TAB_SYSTEM) return;   // no items there
    uint64_t at = LD64(scr + SCR_GRID);
    if (at < 0x1000000 || !mem_guest_readable(at + (uint64_t)game->grid_list, 8)) return;
    at = LD64(at + (uint64_t)game->grid_list);
    if (at < 0x1000000 || !mem_guest_readable(at + HOLDER_LIST, 8)) return;
    uint64_t grid = LD64(at + HOLDER_LIST);
    if (grid < 0x1000000 || !mem_guest_readable(grid + LIST_PAGES, LIST_FILL + 1 - LIST_PAGES)) return;
    int n = (int)LD32(grid + LIST_PAGES);
    uint64_t pages = LD64(grid + LIST_PAGE);
    if (n <= 0 || n > PAGES_MAX || pages < 0x1000000 || !mem_guest_readable(pages, 8 * (size_t)n)) return;
    for (int i = 0; i < n; i++) {
        uint64_t page = LD64(pages + 8 * (uint64_t)i);
        if (page < 0x1000000 || !mem_guest_readable(page + PAGE_ROW, 4)) return;
        *(volatile int32_t *)(uintptr_t)(page + PAGE_ROW) = PAGE_EMPTY;
    }
    *(volatile uint8_t *)(uintptr_t)(grid + LIST_FILL) = 1;
    rt_log("armor sets: the inventory's marks and effects are drawn again");
}

// Each queued write is applied once the game took it.
static void job_step(Cpu *c, const Ctx *x) {
    if (job.settle && job.settle--) return;
    int left = 0;
    for (int p = 0; p < ARMOR_PARTS; p++) {
        int32_t cur;
        if (!job.need[p]) continue;
        if (worn_index(c, x, p, &cur) && cur == job.want[p]) {
            int dress = job.need[p] == 1;   // 2: a slot a costume emptied, which only has to land
            job.need[p] = 0;
            if (!dress || !reread(c, x, p)) continue;
            rt_log("armor sets: %s is a costume; the other parts are emptied", list[cur >= 0 && cur < LIST_MAX ? cur : 0]);
            for (int o = 0; o < ARMOR_PARTS; o++)
                if (o != p) job.need[o] = 2, job.want[o] = -1, put_index(c, x, o, -1);
            left = 1;
            break;
        } else {
            left = 1;
        }
    }
    if (left && ++job.frames > WAIT_FRAMES) {
        rt_log("armor sets: the game did not take the change in time");
        left = 0;
    }
    job.active = left;
    if (left) return;
    look(c, x, 0);
    inventory_repaint();
    place_landed();
    if (job.pins) armor_preview_unpin();   // they are worn now; until here they kept the inventory's Link dressed
    job.pins = 0;
}

static int wear_set(Cpu *c, const Ctx *x, int d) {
    char names[ARMOR_PARTS][ARMOR_ACTOR], what[32];
    plat_mutex_lock(&lock);
    memcpy(names, state.sets[d].set.actor, sizeof names);
    state.last = d;
    plat_mutex_unlock(&lock);
    snprintf(what, sizeof what, "set %d", d + 1);
    return wear(c, x, names, NULL, 0, what);
}

// The pieces pinned in the inventory, the very copies: a dye belongs to one copy.
static void wear_pins(Cpu *c, const Ctx *x) {
    ArmorPick pin[ARMOR_PARTS];
    if (!armor_preview_pinned(pin)) return;
    char names[ARMOR_PARTS][ARMOR_ACTOR];
    int entry[ARMOR_PARTS];
    for (int p = 0; p < ARMOR_PARTS; p++) memcpy(names[p], pin[p].actor, ARMOR_ACTOR), entry[p] = pin[p].entry;
    job.pins = wear(c, x, names, entry, 0, "pinned pieces");
    if (!job.pins) armor_preview_unpin();
    int dye[ARMOR_PARTS], fixed = 0;   // a shared outfit tried on goes on as it was shown
    for (int p = 0; p < ARMOR_PARTS; p++) dye[p] = pin[p].fixed ? pin[p].dye + 1 : -1, fixed |= pin[p].fixed;
    if (fixed) armor_dye_outfit(names, dye, NULL);
    if (wear_missing) menu_toast_value(UI_MENU_OUTFIT_LEFT_OUT, wear_missing, 3500);
}

static void wear_outfit(Cpu *c, const Ctx *x) {
    __typeof__(outfit) o;
    plat_mutex_lock(&lock);
    o = outfit;
    plat_mutex_unlock(&lock);
    wear(c, x, o.names, NULL, 0, "shared outfit");
    armor_dye_outfit(o.names, o.dye, o.look);
    if (wear_missing) menu_toast_value(UI_MENU_OUTFIT_LEFT_OUT, wear_missing, 3500);
}

static void save_set(Cpu *c, const Ctx *x, int d) {
    look(c, x, 1);
    plat_mutex_lock(&lock);
    // Nothing worn, or no worn piece could be read: keep what the set held rather than replace it with an empty set,
    // which the store would then drop (sets_store_locked keeps only sets with a piece).
    if (!state.worn[0][0] && !state.worn[1][0] && !state.worn[2][0]) {
        plat_mutex_unlock(&lock);
        rt_log("armor sets: set %d not saved: no worn piece was read", d + 1);
        menu_toast_value(UI_MENU_ARMOR_SAVE_NONE, d + 1, 2500);
        return;
    }
    memcpy(state.sets[d].set.actor, state.worn, sizeof state.worn);
    for (int p = 0; p < ARMOR_PARTS; p++) state.sets[d].owned[p] = state.worn[p][0] != 0;
    state.last = d;
    derive_locked();
    sets_store_locked();
    rt_log("armor sets: set %d = %s %s %s", d + 1, state.worn[0], state.worn[1], state.worn[2]);
    plat_mutex_unlock(&lock);
    menu_toast_value(UI_MENU_ARMOR_SAVED, d + 1, 2500);
    prefetch_start();
}

// The set that holds exactly these pieces (*same 1), else the first empty one filled with them; -1 when all are used.
static int store_outfit_locked(const char names[ARMOR_PARTS][ARMOR_ACTOR], const char *name, int *same) {
    int d = -1;
    *same = 0;
    for (int k = 0; k < ARMOR_SETS && !*same; k++) {
        const ArmorSetState *s = &state.sets[k];
        *same = s->used;
        for (int p = 0; p < ARMOR_PARTS; p++) *same = *same && !strcmp(s->set.actor[p], names[p]);
        if (*same || (d < 0 && !s->used)) d = k;
    }
    if (d < 0 || *same) return d;
    memset(&state.sets[d], 0, sizeof state.sets[d]);
    for (int p = 0; p < ARMOR_PARTS; p++) snprintf(state.sets[d].set.actor[p], ARMOR_ACTOR, "%s", names[p]);
    snprintf(state.sets[d].set.name, ARMOR_TEXT, "%s", name);
    derive_locked();
    sets_store_locked();
    return d;
}

int armor_sets_import(const char names[ARMOR_PARTS][ARMOR_ACTOR], const char *name) {
    int same;
    plat_mutex_lock(&lock);
    sets_load_locked();
    int d = store_outfit_locked(names, name, &same);
    plat_mutex_unlock(&lock);
    armor_sets_refresh();   // which of its pieces the inventory has
    if (d >= 0) rt_log("armor sets: shared outfit %s set %d = %s %s %s", same ? "is already" : "saved as", d + 1, names[0], names[1], names[2]);
    return d;
}

// The outfit the inventory's Link shows, pins and worn pieces together, becomes a set; nothing is put on. A costume takes
// all three slots, so a pinned one is saved alone, and a worn one is left out once another piece is pinned.
static void save_pins(Cpu *c, const Ctx *x) {
    ArmorPick pin[ARMOR_PARTS];
    if (!armor_preview_pinned(pin)) return;
    look(c, x, 1);
    char names[ARMOR_PARTS][ARMOR_ACTOR];
    plat_mutex_lock(&lock);
    memcpy(names, state.worn, sizeof names);
    plat_mutex_unlock(&lock);
    int worn = 0, last = 0, costume = -1;
    for (int p = 0; p < ARMOR_PARTS; p++) {
        if (names[p][0]) worn++, last = p;
        if (pin[p].actor[0] && armor_preview_is_costume(pin[p].actor)) costume = p;
    }
    if (worn == 1 && !pin[last].actor[0] && reread(c, x, last)) names[last][0] = 0;   // asked as wear does
    for (int p = 0; p < ARMOR_PARTS; p++) {
        if (pin[p].actor[0]) memcpy(names[p], pin[p].actor, ARMOR_ACTOR);
        if (costume >= 0 && p != costume) memset(names[p], 0, ARMOR_ACTOR);
    }
    plat_mutex_lock(&lock);
    int same, d = store_outfit_locked(names, "", &same);
    for (int p = 0; p < ARMOR_PARTS && d >= 0; p++) state.sets[d].owned[p] = list_find(names[p]) >= 0;   // a shared outfit's pins may be missing
    plat_mutex_unlock(&lock);
    if (d < 0) {
        rt_log("armor sets: the pinned outfit was not saved: all sets are used");
        menu_toast(UI_MENU_ARMOR_FULL, 3500);
        return;
    }
    rt_log("armor sets: pinned outfit %s set %d = %s %s %s", same ? "is already" : "saved as", d + 1, names[0], names[1], names[2]);
    menu_toast_value(UI_MENU_ARMOR_SAVED, d + 1, 2500);
    if (!same) prefetch_start();
}

// The quick set (1..ARMOR_QUICK) after the one worn (or put on last), wrapping; -1 when none is saved. A set worn from
// further down the list starts the round at the first quick set.
static int next_set(void) {
    plat_mutex_lock(&lock);
    int from = state.current >= 0 ? state.current : state.last, pick = -1;
    if (from >= ARMOR_QUICK) from = -1;
    for (int k = 1; k <= ARMOR_QUICK && pick < 0; k++) {
        int d = ((from < 0 ? -1 : from) + k + ARMOR_QUICK) % ARMOR_QUICK;
        if (state.sets[d].used && (d != state.current || k == ARMOR_QUICK)) pick = d;
    }
    plat_mutex_unlock(&lock);
    return pick;
}

// ---- wearing by situation: the Depths, cold, heat, night
//
// Temperature: the player's update works out, every frame, the lowest heat and cold resistance level at which Link
// would not suffer where he stands (1.2.1 main+0xb74c94: a loop over the levels with the game's too-hot and too-cold
// checks main+0xb7d174 / 0xb7d0b0, which compare the temperature at Link with each level's limit), and stores them:
// cold at +cold_off, heat at +heat_off of the object in temp_base (1.2.1 main+0xb77780 / 0xb777bc, x20 + 0xa20 /
// 0xa24; 1.4.3 main+0x7244d0 / 0x724514, x26 + 0xa68 / 0xa6c). They depend on the place, the weather and the hour,
// not on what Link wears, so a set put on for the cold does not end the cold. The heat store comes second: the patch
// set armor_sets turns it into a call to host_temperature (page+0xe80), which stores and keeps both values. Measured
// on 1.2.1 by travelling there (TOTK_MAP_TRAVEL_TEST): cold is 0 where it is comfortable and 1 on Hebra's snowfields;
// heat counts its levels from 1, so 1 is comfortable and 2 is the Gerudo Desert at noon. (Death Mountain's burning is
// fire, a separate resistance, not heat.)
static _Atomic int temp_heat = -1, temp_cold = -1;
int armor_cold(void) { return atomic_load(&temp_cold) >= 1; }
static _Atomic uint64_t temp_ns;   // when the values were last stored (they stop while the game is paused)

static void host_temperature(Cpu *c) {
    if (!game) return;
    uint64_t base = c->x[game->temp_base];
    uint32_t heat = (uint32_t)c->x[game->temp_value];
    *(volatile uint32_t *)(uintptr_t)(base + game->heat_off) = heat;   // the replaced instruction
    int cold = *(volatile int32_t *)(uintptr_t)(base + game->cold_off);
    int was_heat = atomic_exchange(&temp_heat, (int)heat), was_cold = atomic_exchange(&temp_cold, cold);
    atomic_store(&temp_ns, plat_now_ns());
    if (was_heat != (int)heat || was_cold != cold) rt_log("armor sets: temperature: cold %d, heat %d", cold, (int)heat);
}

// The hour: the time manager (world +0x98) keeps the time of day at +0x28, in seconds since midnight; it moves a game
// minute a second. -1 when there is no world.
static int day_seconds(void) {
    uint64_t w = LD64(G(game->world_slot));
    if (w < 0x1000000 || !mem_guest_readable(w + 0x98, 8)) return -1;
    uint64_t tm = LD64(w + 0x98);
    if (tm < 0x1000000 || !mem_guest_readable(tm + 0x28, 4)) return -1;
    float s;
    memcpy(&s, (void *)(uintptr_t)(tm + 0x28), 4);
    return s >= 0 && s < 86400.f ? (int)s : -1;
}

static int auto_set(int when) {
    int d = -1;
    plat_mutex_lock(&lock);
    for (int k = 0; k < ARMOR_SETS && d < 0; k++)
        if (state.sets[k].used && state.sets[k].set.automatic == when && armor_auto_offered(when)) d = k;
    plat_mutex_unlock(&lock);
    return d;
}

static int any_auto(void) {
    for (int w = ARMOR_AUTO_DEPTHS; w < ARMOR_AUTO_COUNT; w++)
        if (auto_set(w) >= 0) return 1;
    return 0;
}

// Whether a situation holds now; -1 unknown
static int holds(int when) {
    switch (when) {
    case ARMOR_AUTO_DEPTHS: {
        float xyz[3];
        if (!frame_step_player_pos(xyz)) return -1;
        const char *test = cfg_get("TOTK_ARMOR_DEPTHS_Y");   // for tests: another height (totk.ini.example)
        return xyz[1] < (test && *test ? strtof(test, NULL) : DEPTHS_Y);
    }
    case ARMOR_AUTO_COLD:
    case ARMOR_AUTO_HOT: {
        if (plat_now_ns() - atomic_load(&temp_ns) > 1000000000ull) return -1;   // not stored for a second
        return when == ARMOR_AUTO_COLD ? atomic_load(&temp_cold) >= 1 : atomic_load(&temp_heat) >= 2;
    }
    case ARMOR_AUTO_NIGHT: {
        int s = day_seconds();
        return s < 0 ? -1 : s >= NIGHT_FROM || s < NIGHT_TO;
    }
    }
    return 0;
}

// The situation that wins now among those a set waits for (ARMOR_AUTO_NEVER: none); -1 unknown (no save loaded, a
// menu or a loading screen)
static int situation(void) {
    char scr[48];
    uint64_t node;
    static const char *const screens[] = {"LoadingFade_00", "EventFade_00", "PlayerStatus_00"};
    if (frame_step_world_us() < 0 || menu_ui_focus(scr, sizeof scr, &node)) return -1;
    if (menu_ui_open_mask(screens, 3) != (1u << 2)) return -1;   // HUD alone, neither fade
    for (int w = ARMOR_AUTO_DEPTHS; w < ARMOR_AUTO_COUNT; w++) {
        if (auto_set(w) < 0) continue;
        int h = holds(w);
        if (h < 0) return -1;
        if (h) return w;
    }
    return ARMOR_AUTO_NEVER;
}

static const char *situation_name(int when) {
    static const char *const words[ARMOR_AUTO_COUNT] = {"no situation", "the Depths", "the cold", "the heat", "the night"};
    return when >= 0 && when < ARMOR_AUTO_COUNT ? words[when] : "?";
}

static void place_step(Cpu *c, const Ctx *x) {
    int now = situation();
    uint64_t t = plat_now_ns();
    if (now < 0) return;   // unknown: nothing changes, and the time held so far stands
    if (now != place.seen) place.seen = now, place.since = t;
    if (now == place.in || t - place.since < AUTO_HOLD_NS) return;
    int was = place.in;
    place.in = now;
    // The player changed clothes since the set went on when Link no longer wears what it left on. That outfit, not
    // the set itself, is the measure: a set piece Link does not have stays as it was (wear), so a set worn only in
    // part is still the set the situation put on.
    int changed = 0;
    if (place.set >= 0) {
        look(c, x, 1);
        plat_mutex_lock(&lock);
        changed = memcmp(state.worn, place.after, sizeof place.after) != 0;
        plat_mutex_unlock(&lock);
    }
    if (now != ARMOR_AUTO_NEVER) {
        int d = auto_set(now);
        if (place.set < 0 || changed) {   // the outfit as it is now, to come back to
            look(c, x, 1);
            plat_mutex_lock(&lock);
            memcpy(place.before, state.worn, sizeof place.before);
            plat_mutex_unlock(&lock);
        }
        rt_log("armor sets: %s begins%s", situation_name(now), was != ARMOR_AUTO_NEVER ? " (after another)" : "");
        if (d >= 0 && d != place.set) {
            place.landing = 1;
            if (!wear_set(c, x, d)) place_landed();   // nothing to land
        }
        place.set = d;
    } else if (place.set >= 0) {
        // back to the outfit before, unless the player changed clothes since
        rt_log("armor sets: %s ended%s", situation_name(was), changed ? "; the outfit was changed meanwhile and stays" : "");
        if (!changed) wear(c, x, place.before, NULL, 1, "the outfit before");
        place.set = -1;
    }
}

// The dye of armour list entry i as the game numbers it (equip's fourth argument). GameData keeps the hash of its name.
static int entry_dye(Cpu *c, const Ctx *x, int i) {
    memset(scratch + 0x20, 0, 0x40);
    if (i < 0 ||
        !(rt_call(c, G(game->element), 5, x->mgr, SCRATCH + 0x20, x->pouch, (uint64_t)0x4290322e, (uint64_t)i) & 1) ||
        !(rt_call(c, G(game->get_enum), 4, x->mgr, SCRATCH + 0x40, SCRATCH + 0x20, (uint64_t)0x9a5f7490) & 1))
        return ARMOR_DYE_NONE;
    return armor_dye_number(LD32(SCRATCH + 0x40)) - 1;   // equip counts Blue as 0, undyed is ARMOR_DYE_NONE
}

// The preview's turn: what the inventory's Link shows follows the cursor (armor_preview.c). Not while a real change of
// clothes is landing.
static void preview_step(Cpu *c) {
    ArmorPick want[ARMOR_PARTS];
    if (job.active || !armor_preview_due(want)) return;
    uint64_t keep[19];
    memcpy(keep, c->x, sizeof keep);
    Ctx x;
    if (ctx_get(c, &x)) {
        ArmorPreviewGame g = {G(game->equip), G(game->eu_reread), {-1, -1, -1}};
        for (int p = 0; p < ARMOR_PARTS; p++) {
            int have = worn_index(c, &x, p, &g.worn[p]);
            if (!want[p].actor[0]) continue;
            // the copy A would put on (wear) for the rows, and for a pin whose place changed when the pouch was sorted
            char name[ARMOR_ACTOR];
            if (want[p].entry < 0 || !list_name(c, &x, want[p].entry, name) || strcmp(name, want[p].actor))
                want[p].entry = list_find(want[p].actor);
            int own_dye = entry_dye(c, &x, want[p].entry);
            if (have && want[p].entry >= 0 && g.worn[p] == want[p].entry && (!want[p].fixed || want[p].dye == own_dye))
                memset(&want[p], 0, sizeof want[p]);
            else if (!want[p].fixed) want[p].dye = own_dye;
        }
        armor_preview_apply(c, &g, want);
    }
    memcpy(c->x, keep, sizeof keep);
    c->x[0] = c->x[19];
}

// The dyes picked in the menu (armor_dye.c). Not while a change of clothes is landing.
static void dye_step(Cpu *c) {
    if (job.active || !armor_dye_used() || !armor_dye_due() || frame_step_world_us() < 0) return;
    uint64_t keep[19];
    memcpy(keep, c->x, sizeof keep);
    Ctx x;
    if (ctx_get(c, &x)) {
        ArmorDyeGame g = {G(game->root), G(game->get_struct), G(game->get_int), G(game->get_enum), G(game->get_bool),
                          G(game->element), G(game->get_string), G(game->set_int), G(game->set_enum), G(game->set_bool),
                          G(game->eu_reread), x.mgr, x.pouch, x.eu, {-1, -1, -1}};
        int read = 0;
        for (int p = 0; p < ARMOR_PARTS; p++) read += worn_index(c, &x, p, &g.worn[p]);
        if (read == ARMOR_PARTS) armor_dye_apply(c, &g);
    }
    memcpy(c->x, keep, sizeof keep);
    c->x[0] = c->x[19];
}

// The hood key (TOTK_HOOD_KEY / TOTK_HOOD_PAD): writes the partner's name into the worn head's entry and, once the
// queued write has landed, dresses the head anew. Not in a menu, a dialogue or a loading screen, nor while a change of
// clothes is landing; a press that finds no chance within a second is dropped.
// armor_hood_put (zgw_play.c, the hood that follows the weather) waits as long as it takes, and says nothing without a hood.
#define HOOD_WAIT_NS 1000000000ull
static struct { const char *to; int entry, frames; } hood;
static void hood_step(Cpu *c) {
    uint64_t at = atomic_load(&want_hood);
    if (!at && !hood.to) return;
    uint64_t keep[19];
    memcpy(keep, c->x, sizeof keep);
    Ctx x;
    int32_t i;
    char name[ARMOR_ACTOR], scr[48];
    uint64_t node;
    if (hood.to) {
        if (!ctx_get(c, &x) || !worn_index(c, &x, ARMOR_HEAD, &i) || i != hood.entry || !list_name(c, &x, i, name)) {
            hood.to = NULL;   // the save or the headgear changed under it
        } else if (!strcmp(name, hood.to)) {
            char was[ARMOR_ACTOR];
            snprintf(was, sizeof was, "%s", hood_partner(hood.to));
            reread(c, &x, ARMOR_HEAD);
            look(c, &x, 1);
            // the outfit a situation's set left on is the same one with the hood moved, not a change of clothes
            if (!strcmp(place.after[ARMOR_HEAD], was)) snprintf(place.after[ARMOR_HEAD], ARMOR_ACTOR, "%s", hood.to);
            rt_log("armor hood: %s -> %s (entry %d) after %d frames", was, hood.to, hood.entry, hood.frames);
            hood.to = NULL;
        } else if (++hood.frames > WAIT_FRAMES) {
            rt_log("armor hood: the game did not take %s in time", hood.to);
            hood.to = NULL;
        }
    } else if (plat_now_ns() - at > HOOD_WAIT_NS && atomic_load(&want_hood_up) < 0) {
        atomic_store(&want_hood, 0);
        rt_log("armor hood: not now; the press is dropped");
    } else if (!job.active && frame_step_world_us() >= 0 && !menu_ui_focus(scr, sizeof scr, &node) && ctx_get(c, &x)) {
        int up = atomic_load(&want_hood_up);
        atomic_store(&want_hood, 0);
        const char *to = NULL;
        if (worn_index(c, &x, ARMOR_HEAD, &i) && i >= 0 && list_name(c, &x, i, name)) to = hood_partner(name);
        if (to && up >= 0 && hood_raised(name) == up) to = NULL;   // it is that way already
        if (to) {
            // list_name left the entry's handle at scratch+0x20
            ST64(SCRATCH + 0x60, (uint64_t)(uintptr_t)to);
            rt_call(c, G(game->set_string), 4, x.mgr, SCRATCH + 0x60, SCRATCH + 0x20, (uint64_t)0x25efa387);
            hood.to = to, hood.entry = i, hood.frames = 0;
        } else if (up < 0) {
            menu_toast(UI_MENU_HOOD_NONE, 2500);
        }
    }
    memcpy(c->x, keep, sizeof keep);
    c->x[0] = c->x[19];
}

// main+0xb9e5fc (1.2.1 main+0x2a27f44) `mov x0, x19`, before the main loop's per-frame call.
static void host_frame(Cpu *c) {
    c->x[0] = c->x[19];   // the replaced instruction
    static unsigned frame;
    frame++;
    fuse_hide_step();
    spawner_frame(c);
    hood_step(c);
    if (hood.to) return;   // the other changes of clothes wait until the hood has moved
    preview_step(c);
    dye_step(c);
    // while a change is landing the requests wait for the next frames
    int next = 0, go_back = 0, wear_d = -1, save_d = -1, refresh = 0, places = 0, pins = 0, pins_save = 0, shared = 0;
    char row[ARMOR_PARTS][ARMOR_ACTOR];
    int apply_row = 0;
    if (!job.active) {
        if (atomic_load(&pending_row)) {
            plat_mutex_lock(&lock);
            memcpy(row, selected, sizeof row);
            atomic_store(&pending_row, 0);
            plat_mutex_unlock(&lock);
            apply_row = inv_armor_rows();
        }
        next = atomic_exchange(&want_next, 0), go_back = atomic_exchange(&want_back, 0);
        wear_d = atomic_exchange(&want_wear, -1), save_d = atomic_exchange(&want_save, -1);
        refresh = atomic_exchange(&want_refresh, 0), pins = atomic_exchange(&want_pins, 0);
        shared = atomic_exchange(&pending_outfit, 0);
        pins_save = atomic_exchange(&want_pins_save, 0) && atomic_load(&sets_enabled);
        if (apply_row || !atomic_load(&sets_enabled)) {
            next = go_back = 0;
            wear_d = save_d = -1;
        } else places = !(frame % 15) && (place.set >= 0 || any_auto());
        if (!apply_row && !shared && !pins && !pins_save && !next && !go_back && wear_d < 0 && save_d < 0 && !refresh && !places) return;
    }
    uint64_t keep[19];   // the loop's next instructions still use x8 and the others
    memcpy(keep, c->x, sizeof keep);
    Ctx x;
    if (ctx_get(c, &x)) {
        if (job.active) {
            job_step(c, &x);
        } else {
            // GameData answers on the title screen too, with no outfit: the inventory is read once a save is loaded
            if (refresh && frame_step_world_us() < 0) atomic_store(&want_refresh, 1);
            else if (refresh) look(c, &x, 1);
            if (apply_row && frame_step_world_us() >= 0) wear(c, &x, row, NULL, 0, "inventory row");
            else if (shared && frame_step_world_us() >= 0) wear_outfit(c, &x);
            else if (pins_save && frame_step_world_us() >= 0) save_pins(c, &x);
            else if (pins && frame_step_world_us() >= 0) wear_pins(c, &x);
            else if (save_d >= 0) save_set(c, &x, save_d);
            // One change at a time: the next one compares with what Link wears, which is only known once this one landed.
            if (wear_d >= 0) {
                if (job.active) atomic_store(&want_wear, wear_d);
                else wear_set(c, &x, wear_d);
            }
            if (next && job.active) {
                atomic_store(&want_next, 1);
            } else if (next) {
                int d = next_set();
                if (d >= 0) wear_set(c, &x, d);
                else menu_toast(UI_MENU_ARMOR_NONE_SAVED, 2500);
            }
            if (go_back && job.active) {
                atomic_store(&want_back, 1);
            } else if (go_back) {
                if (have_back) {
                    char to[ARMOR_PARTS][ARMOR_ACTOR];
                    memcpy(to, back, sizeof to);
                    wear(c, &x, to, NULL, 1, "the outfit before");
                } else {
                    menu_toast(UI_MENU_ARMOR_BACK_NONE, 2500);
                }
            }
            if (places && !job.active) place_step(c, &x);
        }
    } else {
        if (next || go_back || wear_d >= 0 || save_d >= 0) rt_log("armor sets: no save is loaded; the request is dropped");
        if (refresh) atomic_store(&want_refresh, 1);   // the inventory is read once a save is loaded
    }
    memcpy(c->x, keep, sizeof keep);
    c->x[0] = c->x[19];
}

// The full set bonus (patch set full_set_bonus, the QOL row TOTK_FULL_SET_BONUS): the end of the game's ArmorParam
// reader (1.2.1 main+0x14ed0c8, 1.4.3 main+0x9fc9a8), `mov w0, w21` with x20 = the param being read. The game grants
// a series' set bonus when all three worn pieces have ActivateSetBonus (param+0x16c), which the armour data sets from
// two stars on (Rank, param+0x13c, 3). The setting lowers that: `star1` sets the flag from one star on (Rank 2), `any`
// on every piece. The flag is only ever set, never cleared, so a piece the data (or a mod) already grants keeps it. The
// reader runs once per table of the $parent chain; the last run sees the piece's own Rank. A piece of no series still
// earns nothing, since the set bonus list names series only.
#define ARMOR_PARAM_SET_BONUS 0x16c
#define ARMOR_PARAM_RANK 0x13c
static void host_set_bonus(Cpu *c) {
    c->x[0] = (uint32_t)c->x[21];   // the replaced instruction
    uint64_t p = c->x[20];
    if (!p) return;
    int any = !strcmp(cfg_value("TOTK_FULL_SET_BONUS"), "any");
    if (any || *(volatile int32_t *)(uintptr_t)(p + ARMOR_PARAM_RANK) >= 2)
        *(volatile uint8_t *)(uintptr_t)(p + ARMOR_PARAM_SET_BONUS) = 1;
}

// The menu's reordering: the two sets trade places, with what refers to them by number (the set put on last, the set
// a situation put on), so moving a set into 1..ARMOR_QUICK puts it on the next-set key.
void armor_sets_move(int set, int step) {
    int to = set + step;
    if (set < 0 || set >= ARMOR_SETS || to < 0 || to >= ARMOR_SETS) return;
    plat_mutex_lock(&lock);
    sets_load_locked();
    ArmorSetState t = state.sets[set];
    state.sets[set] = state.sets[to];
    state.sets[to] = t;
    if (state.last == set) state.last = to;
    else if (state.last == to) state.last = set;
    if (place.set == set) place.set = to;
    else if (place.set == to) place.set = set;
    derive_locked();
    sets_store_locked();
    plat_mutex_unlock(&lock);
    rt_log("armor sets: set %d moved to %d", set + 1, to + 1);
}

int armor_sets_free(void) {
    plat_mutex_lock(&lock);
    sets_load_locked();
    int d = -1;
    for (int k = 0; k < ARMOR_SETS && d < 0; k++)
        if (!state.sets[k].used) d = k;
    plat_mutex_unlock(&lock);
    return d;
}

__attribute__((constructor)) static void armor_sets_register(void) {
    game = rt_game_version == 143 ? &g143 : rt_game_version == 121 ? &g121 : 0;
    if (!game) return;
    rt_register_host(RT_PATCH_PAGE + 0xe60, host_frame);
    rt_register_host(RT_PATCH_PAGE + 0xe70, host_set_bonus);
    rt_register_host(RT_PATCH_PAGE + 0xe80, host_temperature);
}

#else

void armor_pouch_wear(const char names[ARMOR_PARTS][ARMOR_ACTOR]) { (void)names; }
const char *armor_profile(void) { return ""; }
int armor_pouch_snapshot(ArmorPouch *out) { (void)out; return 0; }
int armor_sets_live(void) { return 0; }
int armor_hood_available(void) { return 0; }
void armor_hood_request(void) {}
void armor_hood_put(int up) { (void)up; }
int armor_cold(void) { return 0; }
void armor_sets_state(ArmorState *out) { memset(out, 0, sizeof *out), out->current = out->last = -1; }
void armor_sets_refresh(void) {}
void armor_sets_outfit(const char names[ARMOR_PARTS][ARMOR_ACTOR], const int dye[ARMOR_PARTS], const int look[ARMOR_LOOKS]) { (void)names, (void)dye, (void)look; }
int armor_sets_import(const char names[ARMOR_PARTS][ARMOR_ACTOR], const char *name) { (void)names, (void)name; return -1; }
int armor_sets_owned(const char names[ARMOR_PARTS][ARMOR_ACTOR], int owned[ARMOR_PARTS]) { (void)names; memset(owned, 0, ARMOR_PARTS * sizeof *owned); return 0; }
void armor_sets_pins(void) {}
void armor_sets_pins_save(void) {}
void armor_sets_hotkey(int back) { (void)back; }
void armor_sets_wear(int set) { (void)set; }
void armor_sets_save(int set) { (void)set; }
void armor_sets_clear(int set) { (void)set; }
void armor_sets_move(int set, int step) { (void)set, (void)step; }
int armor_sets_free(void) { return -1; }
void armor_sets_name(int set, const char *utf8) { (void)set, (void)utf8; }
void armor_sets_auto(int set, int when) { (void)set, (void)when; }
void armor_sets_title(const ArmorState *st, int i, char *out, size_t cap) { (void)st, snprintf(out, cap, "%d", i + 1); }
uint64_t armor_sets_shown_ns(void) { return 0; }

#endif
