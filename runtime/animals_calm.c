// "Animals ignore Link" (TOTK_CHEAT_ANIMALS, the Cheats tab): wildlife does not notice Link or his companions.
//
// Every creature has a perception receiver, a component with up to six senses. It collects the perceivable things
// around it: a question to the physics world finds what is near, and whatever makes a noise in earshot is added without
// that question. Each sense then judges the things it collected. Both steps carry a filter, one bit for each kind of
// thing: the question takes a row of the table SubLayerHitMaskSensorCollection in Phive/Config/PhiveConfig.byml, and
// each sense has a mask of its own, copied from a row when the creature is made (1.2.1 main+0x67e01c and 0x64dc30, 1.4.3
// near main+0x27a6b3c and at 0x451ffc).
//
// Wildlife and farm animals ask with rows of their own, PerceptionFilterPrey and, once alarmed,
// PerceptionFilterPreyInAlerted; their sight uses PerceptionFilterPreySight. No monster uses these, and bears, wolves,
// horses and cuccos have others. Link's bit is taken out of the rows, which the game reads at every question. Their
// hearing and intuition use PerceptionFilterNone, which lets everything through and which monsters share, so there the
// bit comes out of the masks of the animals themselves: ten times a second for those that are new. The sense for terrors
// (fire, blasts, being hit) is left alone. Switching off puts every bit back. The file stays as it is.
//
// The rows are found by name, and the bits come from the row PerceptionFilterPlayerSageOnly, which is Link and the sages:
// a sage walking along would scare the animals just the same. A table that does not look like this is left alone, and so
// is a sense whose mask is not one of the four.
#include "animals_calm.h"

#include <stdint.h>
#include <string.h>

#include "actors.h"
#include "cfg.h"
#include "cpu.h"
#include "host.h"
#include "layout.h"
#include "platform/platform.h"

enum {
    CONFIG = 0x18,                // in the physics system object: the loaded PhiveConfig
    MASKS = 0x70, NAMES = 0x3b0,  // in it, the table: {u32 count, u32 *masks} and {s32 count, s32 room, char **names}
    MAX_ROWS = 256,
    PART_RECEIVER = 0x380,        // the perception receiver among an actor's components
    RECEIVER_ROW = 0x38,          // in it: the row it asks with (u8)
    RECEIVER_SENSES = 0x40,       // and pointers to its senses: 1 sight, 2 hearing, 3 terror, 4 intuition
    SENSE_MASK = 0x18,            // in a sense: its mask, and the one that takes its place for a while
};
#define WALK_NS 100000000ull
static const char *const g_rows[] = {"PerceptionFilterPrey", "PerceptionFilterPreySight", "PerceptionFilterPreyInAlerted",
                                     "PerceptionFilterNone"};   // the last is only compared with, never changed
enum { NROWS = (int)(sizeof g_rows / sizeof *g_rows), NONE = NROWS - 1 };

static uint64_t g_at[NROWS];       // where the rows' masks are, once found
static uint32_t g_row[NROWS], g_mask[NROWS];   // their places in the table and their masks as the game has them
static uint32_t g_link;            // the bits to take out: Link and the sages
static int g_state;                // 0 not looked for or not loaded yet, 1 found, -1 not the table described above
static int g_on, g_changed;       // g_changed: the senses changed in one walk
static PlatMutex g_lock = PLAT_MUTEX_INIT;   // more than one game thread reads the pad

int animals_calm_supported(void) { return rt_game_version == 121 || rt_game_version == 143; }

static uint64_t read_ptr(uint64_t a) { return a >= 0x10000 && !(a & 7) && mem_guest_readable(a, 8) ? LD64(a) : 0; }

static int name_is(uint64_t at, const char *want) {
    size_t n = strlen(want) + 1;
    return at >= 0x10000 && mem_guest_readable(at, n) && !memcmp((const void *)(uintptr_t)at, want, n);
}

// 0: the game has not loaded the table yet
static int find_rows(void) {
    // The physics system object: 1.2.1 reaches it through a pointer to the variable, 1.4.3 reads the variable itself
    uint64_t system = rt_game_version == 121 ? read_ptr(read_ptr(MOD_MAIN_BASE + 0x462E038))
                                             : read_ptr(MOD_MAIN_BASE + 0x3AD27C8);
    uint64_t config = system ? read_ptr(system + CONFIG) : 0;
    if (!config || !mem_guest_readable(config + MASKS, 16) || !mem_guest_readable(config + NAMES, 16)) return 0;
    uint32_t count = LD32(config + MASKS), named = LD32(config + NAMES);
    uint64_t masks = read_ptr(config + MASKS + 8), names = read_ptr(config + NAMES + 8);
    if (!count || !masks || !names || named < count) return 0;   // the names are filled in one by one while it loads
    if (count > MAX_ROWS || !mem_guest_readable(masks, 4ull * count) || !mem_guest_readable(names, 8ull * count)) return -1;
    uint64_t at[NROWS] = {0};
    uint32_t link = 0;
    for (uint32_t i = 0; i < count; i++) {
        uint64_t name = LD64(names + 8ull * i);
        for (int r = 0; r < NROWS; r++)
            if (name_is(name, g_rows[r])) at[r] = masks + 4ull * i, g_row[r] = i;
        if (name_is(name, "PerceptionFilterPlayerSageOnly")) link = LD32(masks + 4ull * i);
    }
    if (!link || __builtin_popcount(link) > 4) return -1;
    for (int r = 0; r < NROWS; r++)
        if (!at[r] || (LD32(at[r]) & link) != link) return -1;
    for (int r = 0; r < NROWS; r++) g_at[r] = at[r], g_mask[r] = LD32(at[r]);
    g_link = link;
    return 1;
}

static void set_bits(uint64_t at, int out) {
    uint32_t *mask = (uint32_t *)(uintptr_t)at;
    if (out) __atomic_fetch_and(mask, ~g_link, __ATOMIC_RELAXED);
    else __atomic_fetch_or(mask, g_link, __ATOMIC_RELAXED);
}

static void one_receiver(uint64_t receiver) {
    static const int senses[] = {1, 2, 4};
    if (!mem_guest_readable(receiver, 0x80)) return;
    uint32_t row = LD8(receiver + RECEIVER_ROW);
    if (row != g_row[0] && row != g_row[2]) return;
    for (int i = 0; i < 3; i++) {
        uint64_t sense = read_ptr(receiver + RECEIVER_SENSES + 8ull * (uint64_t)senses[i]);
        if (!sense || !mem_guest_readable(sense, 0x40)) continue;
        for (uint64_t at = sense + SENSE_MASK; at <= sense + SENSE_MASK + 4; at += 4) {
            uint32_t now = LD32(at);
            for (int r = 0; r < NROWS; r++)
                if (now == (g_on ? g_mask[r] : g_mask[r] & ~g_link)) { set_bits(at, g_on), g_changed++; break; }
        }
    }
}

void animals_calm_guest(void) {
    static uint64_t walked;
    int want = cfg_bool("TOTK_CHEAT_ANIMALS");
    if ((!want && !g_on) || g_state < 0 || !animals_calm_supported() || !plat_mutex_trylock(&g_lock)) return;
    if (!g_state) {
        g_state = find_rows();
        if (g_state < 0) rt_log("animals ignore Link: the game's perception filters are not as expected: nothing is changed");
    }
    uint64_t now = plat_now_ns();
    if (g_state > 0 && (want != g_on || now - walked >= WALK_NS)) {
        int switched = want != g_on;
        for (int r = 0; switched && r < NONE; r++) set_bits(g_at[r], want);
        g_on = want, g_changed = 0, walked = now;
        actors_each_part(PART_RECEIVER, one_receiver);
        if (switched)
            rt_log("animals ignore Link: %s (filters now 0x%x, 0x%x, 0x%x; %d senses of the animals here)", want ? "on" : "off",
                   LD32(g_at[0]), LD32(g_at[1]), LD32(g_at[2]), g_changed);
    }
    plat_mutex_unlock(&g_lock);
}
