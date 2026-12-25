// Dyeing what Link wears from the menu (game 1.2.1 and 1.4.3), without the dye shop. Free, and saved as the shop does.
//
// The cloth dye. Each entry of the armour pouch's list keeps its dye in the enum ColorVariation (0x9a5f7490), stored as
// the murmur3 hash of the dye's name. A write is queued and lands a frame or so later; the EquipmentUser then puts the
// piece on again with the new dye, as armor_sets.c does for a change of clothes.
//
// ZGW's colors. ZGW adds the struct ZGW.ArmorDye.Customization to the save: Global has a number for Skin, Hair, Eye,
// Nail, and Families has a struct per armour piece with the same numbers and a switch Override<name> for each, which
// makes the piece use its own number instead of Global's. All ranks of a piece share one family: Families maps every
// armour actor's name to the struct of the first rank, so the struct has to be looked up there and its name not be put
// together from the actor's. ZGW's scripts on the worn pieces read these fields themselves, so writing them is all there
// is to do. ZGW_STATIC.Config.Max<name> is the highest number. Without ZGW the structs do not exist and nothing is
// offered. ZGW's own menu in the dye shop reads and writes the same fields.
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "armor_dye.h"
#include "armor_preview.h"
#include "cfg.h"
#include "host.h"
#include "platform/platform.h"

#define READ_EVERY 15         // frames between two looks while the menu shows the rows
#define ASKED_NS 1000000000ull
#define WAIT_FRAMES 60        // a queued write that has not landed by then is given up
#define SETTLE_FRAMES 6       // after ZGW's fields were written until they are read again

#define H_LIST 0x4290322eu    // the armour pouch's list
#define H_NAME 0x25efa387u
#define H_COLOR 0x9a5f7490u   // ColorVariation

static const char *const dye_names[ARMOR_DYES] = {"None", "Blue", "Red", "Yellow", "White", "Black", "Purple", "Green",
    "LightBlue", "Navy", "Orange", "Pink", "Crimson", "LightYellow", "Brown", "Gray"};
static const char *const look_names[ARMOR_LOOKS] = {"Skin", "Hair", "Eye", "Nail"};
static const int look_most[ARMOR_LOOKS] = {17, 21, 20, 17};   // when the config cannot be read
static const uint8_t look_parts[ARMOR_LOOKS] = {7, 7, 1, 6};  // 1 << ARMOR_*: the pieces whose scripts use it
static const char *const bare[ARMOR_PARTS] = {"Armor_999_Head", "Armor_Default_Upper", "Armor_Default_Lower"};

static PlatMutex lock = PLAT_MUTEX_INIT;
static ArmorDyeState state;   // under lock, with the wishes below
static int known;
static int want_dye[ARMOR_PARTS] = {-1, -1, -1};
static struct { int set, value, own; } want_look[ARMOR_LOOKS];
static int want_shared;
static _Atomic uint64_t asked_ns;
static _Atomic int used, wishes;

static uint32_t name_hash(const char *s) {   // murmur3, 32 bits, seed 0: how GameData names things
    size_t n = strlen(s), i = 0;
    uint32_t h = 0, k;
    for (; i + 4 <= n; i += 4) {
        memcpy(&k, s + i, 4);
        k *= 0xcc9e2d51u, k = k << 15 | k >> 17, h ^= k * 0x1b873593u;
        h = (h << 13 | h >> 19) * 5 + 0xe6546b64u;
    }
    k = 0;
    for (size_t j = n; j-- > i;) k = k << 8 | (uint8_t)s[j];
    if (n > i) k *= 0xcc9e2d51u, k = k << 15 | k >> 17, h ^= k * 0x1b873593u;
    h ^= (uint32_t)n, h ^= h >> 16, h *= 0x85ebca6bu, h ^= h >> 13, h *= 0xc2b2ae35u;
    return h ^ h >> 16;
}

int armor_dye_number(uint32_t hash) {
    for (int d = 1; d < ARMOR_DYES; d++)
        if (name_hash(dye_names[d]) == hash) return d;
    return 0;
}

// ---- the menu's side, any thread
int armor_dye_state(ArmorDyeState *out) {
    atomic_store(&asked_ns, plat_now_ns());
    atomic_store(&used, 1);
    plat_mutex_lock(&lock);
    int ok = known;
    if (ok) *out = state;
    plat_mutex_unlock(&lock);
    return ok;
}

int armor_dye_used(void) { return atomic_load(&used); }

// The wish shows at once: the state holds it until the game's own value is read again after the write.
void armor_dye_wear(int part, int dye) {
    if (part < 0 || part > ARMOR_PARTS || dye < 0 || dye >= ARMOR_DYES) return;
    plat_mutex_lock(&lock);
    for (int p = 0; p < ARMOR_PARTS; p++) {
        ArmorPiece pc;
        if ((part != ARMOR_PARTS && part != p) || !known || !state.actor[p][0]) continue;
        armor_piece(state.actor[p], &pc);
        if (!pc.dyeable) continue;
        want_dye[p] = state.dye[p] = dye;
        atomic_store(&wishes, 1);
    }
    plat_mutex_unlock(&lock);
}

void armor_dye_look(int look, int value, int own) {
    if (look < 0 || look >= ARMOR_LOOKS) return;
    plat_mutex_lock(&lock);
    if (known && state.zgw && value >= 0 && value <= state.most[look]) {
        want_look[look].set = 1, want_look[look].value = value, want_look[look].own = own;
        state.look[look] = value, state.own[look] = own;
        atomic_store(&wishes, 1);
    }
    plat_mutex_unlock(&lock);
}

void armor_dye_outfit(const char actor[ARMOR_PARTS][ARMOR_ACTOR], const int dye[ARMOR_PARTS], const int look[ARMOR_LOOKS]) {
    atomic_store(&used, 1);
    plat_mutex_lock(&lock);
    for (int p = 0; p < ARMOR_PARTS; p++) {
        if (!actor[p][0] || dye[p] < 0 || dye[p] >= ARMOR_DYES) continue;
        memcpy(state.actor[p], actor[p], ARMOR_ACTOR);   // armor_dye_apply drops the wish when Link wears another piece
        want_dye[p] = state.dye[p] = dye[p];
    }
    for (int k = 0; look && k < ARMOR_LOOKS; k++)
        if (look[k] >= 0) want_look[k].set = 1, want_look[k].value = look[k], want_look[k].own = 1;
    atomic_store(&wishes, 1);
    plat_mutex_unlock(&lock);
}

void armor_dye_shared(void) {
    plat_mutex_lock(&lock);
    if (known && state.zgw) want_shared = 1, atomic_store(&wishes, 1);
    plat_mutex_unlock(&lock);
}

// ---- the main thread's side
static _Alignas(16) uint8_t scratch[0x80];   // guest addresses are host addresses
#define SCRATCH ((uint64_t)(uintptr_t)scratch)
enum { ENTRY = 0x00, SHARED = 0x10, FAMILIES = 0x20, FAMILY = 0x30, CONFIG = 0x40, OUT = 0x50 };   // handles; a value
static struct { int need, want, entry, frames; } job[ARMOR_PARTS];
static int settle;

static int busy(void) { return job[0].need || job[1].need || job[2].need; }

int armor_dye_due(void) {
    static unsigned frame;
    frame++;
    if (settle && settle--) return 0;
    if (atomic_load(&wishes) || busy()) return 1;
    return frame % READ_EVERY == 0 && plat_now_ns() - atomic_load(&asked_ns) < ASKED_NS;
}

static int handle(Cpu *c, const ArmorDyeGame *g, int at, uint64_t parent, uint32_t hash) {
    memset(scratch + at, 0, 0x10);
    if (!parent) return (int)(rt_call(c, g->root, 3, g->mgr, SCRATCH + at, (uint64_t)hash) & 1);
    return (int)(rt_call(c, g->get_struct, 4, g->mgr, SCRATCH + at, parent, (uint64_t)hash) & 1);
}

static int get(Cpu *c, const ArmorDyeGame *g, uint64_t fn, int at, const char *name, uint32_t *out) {
    memset(scratch + OUT, 0, 0x10);
    if (!(rt_call(c, fn, 4, g->mgr, SCRATCH + OUT, SCRATCH + at, (uint64_t)name_hash(name)) & 1)) return 0;
    *out = fn == g->get_bool ? scratch[OUT] : LD32(SCRATCH + OUT);
    return 1;
}

static void put(Cpu *c, const ArmorDyeGame *g, uint64_t fn, int at, const char *name, uint32_t value) {
    rt_call(c, fn, 4, g->mgr, (uint64_t)value, SCRATCH + at, (uint64_t)name_hash(name));
}

static int entry(Cpu *c, const ArmorDyeGame *g, int i) {
    memset(scratch + ENTRY, 0, 0x10);
    return i >= 0 && (rt_call(c, g->element, 5, g->mgr, SCRATCH + ENTRY, g->pouch, (uint64_t)H_LIST, (uint64_t)i) & 1);
}

// The family of a worn piece (or of the bare body) into FAMILY
static int family(Cpu *c, const ArmorDyeGame *g, const ArmorDyeState *s, int p) {
    return handle(c, g, FAMILY, SCRATCH + FAMILIES, name_hash(s->actor[p][0] ? s->actor[p] : bare[p]));
}

static void read_all(Cpu *c, const ArmorDyeGame *g, ArmorDyeState *s) {
    memset(s, 0, sizeof *s);
    for (int p = 0; p < ARMOR_PARTS; p++) {
        if (g->worn[p] < 0 || !entry(c, g, g->worn[p])) continue;
        memset(scratch + OUT, 0, 0x10);
        if (rt_call(c, g->get_string, 4, g->mgr, SCRATCH + OUT, SCRATCH + ENTRY, (uint64_t)H_NAME) & 1) {
            const char *name = (const char *)(uintptr_t)LD64(SCRATCH + OUT);
            if (name) snprintf(s->actor[p], ARMOR_ACTOR, "%s", name);
        }
        memset(scratch + OUT, 0, 0x10);
        if (rt_call(c, g->get_enum, 4, g->mgr, SCRATCH + OUT, SCRATCH + ENTRY, (uint64_t)H_COLOR) & 1)
            s->dye[p] = armor_dye_number(LD32(SCRATCH + OUT));
    }
    uint32_t v;
    if (!handle(c, g, SHARED, 0, name_hash("ZGW.ArmorDye.Customization.Global")) ||
        !handle(c, g, FAMILIES, 0, name_hash("ZGW.ArmorDye.Customization.Families")) ||
        !get(c, g, g->get_int, SHARED, "Skin", &v))
        return;
    s->zgw = 1;
    int config = handle(c, g, CONFIG, 0, name_hash("ZGW_STATIC.Config"));
    char name[32];
    for (int k = 0; k < ARMOR_LOOKS; k++) {
        s->most[k] = look_most[k];
        snprintf(name, sizeof name, "Max%s", look_names[k]);
        if (config && get(c, g, g->get_int, CONFIG, name, &v) && v > 0 && v < 256) s->most[k] = (int)v;
        if (get(c, g, g->get_int, SHARED, look_names[k], &v)) s->look[k] = (int)v;
        else s->most[k] = 0;   // an older ZGW without this one
    }
    for (int p = ARMOR_PARTS; p-- > 0;) {
        if (!family(c, g, s, p)) continue;
        for (int k = 0; k < ARMOR_LOOKS; k++) {
            snprintf(name, sizeof name, "Override%s", look_names[k]);
            if (!(look_parts[k] >> p & 1) || !get(c, g, g->get_bool, FAMILY, name, &v) || !v) continue;
            s->own[k] = 1;
            if (get(c, g, g->get_int, FAMILY, look_names[k], &v)) s->look[k] = (int)v;
        }
    }
}

static void write_look(Cpu *c, const ArmorDyeGame *g, const ArmorDyeState *s, int k, int value, int own) {
    char name[32];
    snprintf(name, sizeof name, "Override%s", look_names[k]);
    if (!own && value >= 0) put(c, g, g->set_int, SHARED, look_names[k], (uint32_t)value);
    for (int p = 0; p < ARMOR_PARTS; p++) {
        uint32_t v = 0;
        if (!(look_parts[k] >> p & 1) || !family(c, g, s, p) || !get(c, g, g->get_bool, FAMILY, name, &v)) continue;
        if (own) put(c, g, g->set_int, FAMILY, look_names[k], (uint32_t)value);
        if (!!v != own) put(c, g, g->set_bool, FAMILY, name, (uint32_t)own);
    }
}

void armor_dye_apply(Cpu *c, const ArmorDyeGame *g) {
    static ArmorDyeState s;
    read_all(c, g, &s);
    int dye[ARMOR_PARTS], shared;
    __typeof__(want_look) look;
    plat_mutex_lock(&lock);
    memcpy(dye, want_dye, sizeof dye), memcpy(look, want_look, sizeof look), shared = want_shared;
    // the clothes changed between the pick and now: the dye was meant for the piece worn then
    for (int p = 0; p < ARMOR_PARTS; p++)
        if (strcmp(s.actor[p], state.actor[p])) dye[p] = -1;
    memset(want_dye, -1, sizeof want_dye), memset(want_look, 0, sizeof want_look), want_shared = 0;
    atomic_store(&wishes, 0);
    plat_mutex_unlock(&lock);

    for (int p = 0; p < ARMOR_PARTS; p++) {
        if (dye[p] < 0 || !entry(c, g, g->worn[p])) continue;
        rt_call(c, g->set_enum, 4, g->mgr, (uint64_t)name_hash(dye_names[dye[p]]), SCRATCH + ENTRY, (uint64_t)H_COLOR);
        job[p].need = 1, job[p].want = dye[p], job[p].entry = g->worn[p], job[p].frames = 0;
        rt_log("armor dye: %s: %s -> %s", s.actor[p], dye_names[s.dye[p]], dye_names[dye[p]]);
    }
    for (int k = 0; k < ARMOR_LOOKS; k++) {
        if (shared) write_look(c, g, &s, k, -1, 0), settle = SETTLE_FRAMES;
        if (!look[k].set || !s.zgw || look[k].value > s.most[k]) continue;   // a shared outfit can ask for a color this ZGW lacks
        write_look(c, g, &s, k, look[k].value, look[k].own), settle = SETTLE_FRAMES;
        rt_log("armor dye: ZGW %s %d for %s", look_names[k], look[k].value, look[k].own ? "this outfit" : "every outfit");
    }
    for (int p = 0; p < ARMOR_PARTS; p++) {
        if (!job[p].need || dye[p] >= 0) continue;
        if (job[p].entry != g->worn[p]) job[p].need = 0;   // taken off meanwhile; the dye stays with the piece
        else if (s.dye[p] == job[p].want) {
            job[p].need = 0;
            rt_call(c, g->eu_reread, 2, g->eu, (uint64_t)(9 + p));
        } else if (++job[p].frames > WAIT_FRAMES) {
            job[p].need = 0;
            rt_log("armor dye: the game did not take the dye of %s", s.actor[p]);
        }
    }
    if (busy() || settle) return;   // the state shows the wish until then
    plat_mutex_lock(&lock);
    if (!atomic_load(&wishes)) state = s, known = 1;
    plat_mutex_unlock(&lock);
}
