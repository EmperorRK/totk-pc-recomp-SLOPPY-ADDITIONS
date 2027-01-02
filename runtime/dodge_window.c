// Perfect dodge window (TOTK_DODGE_WINDOW, per cent) and its slow motion (TOTK_DODGE_SLOWDOWN).
//
// The game's attack manager keeps a record for everyone who is under attack: who attacks, the attack's direction, and a
// bit that says the hit is near enough for a perfect dodge. The bit comes on 0.2 to 0.35 s before the hit. A hop looks at
// it once, as it starts: if it is on and the hop's way fits the attack, the game slows the world down and lets Link answer
// with a flurry rush. All times here are the world's, so the window is as long at every frame rate.
//
// Above 100 % a hop that started a little before the bit came on counts too: when it comes on, the same steps are done
// here that the hop's node does. Below 100 % the manager's own switch for "no dodge counts" is held on for the first part
// of the window, so the hop has to come nearer to the hit; at 0 % it stays on.
//
// The flurry rush is offered only while the world is slowed, so without slow motion the game still goes through its steps,
// but at a speed of 0.999: that counts as slowed and looks like the normal speed.
#include "dodge_window.h"

#include <stddef.h>
#include <string.h>

#include "cfg.h"
#include "frame_rate.h"
#include "host.h"
#include "hostfn.h"
#include "layout.h"
#include "platform/platform.h"
#include "tap_sprint.h"

enum { WINDOW_US = 300000, SHORTEST_US = 200000, SAME_US = 100000 };   // the game's window as a rule and at its shortest; the
                                                                       // bit blinks within one attack

int dodge_window_step(DodgeWindow *d, int64_t now, double share, int hop, int open) {
    if (now < d->now) *d = (DodgeWindow){0};   // another world
    d->now = now;
    if (hop && hop != d->hop) d->hopped = now, d->kind = hop, d->fresh = 1;
    d->hop = hop;
    int opens = open && !d->open && now >= d->same;
    d->open = open;
    if (opens) {
        d->opened = now;
        d->shut = share < 1 ? now + (int64_t)((1 - share) * SHORTEST_US) : now;
        d->same = d->shut + SAME_US;
    }
    if (open && d->same < now + SAME_US) d->same = now + SAME_US;
    if (share <= 0) return DODGE_SHUT;
    if (share < 1) return now < d->shut ? DODGE_SHUT : DODGE_LEAVE;
    return open && d->fresh && d->hopped < d->opened && (double)(d->opened - d->hopped) <= (share - 1) * WINDOW_US ? DODGE_GIVE : DODGE_LEAVE;
}

// ---- the game's side. Addresses in main, the same functions on both versions
typedef struct {
    uint32_t manager;            // the pointer to the attack manager
    uint32_t record, attacker;   // (Link's sensor): his record or 0; (record): the handle of who attacks
    uint32_t side, back;         // (Link): a side hop, a backflip fits the attack, and it is not the one dodged last
    uint32_t slowed;             // (): the world is slowed already
    uint32_t dodged, note;       // (player, handle): marks the record as dodged; (7): what the hop's node tells at the end
    uint32_t slow;               // in the player component: the request for slow motion
    uint32_t rates;              // the pointer to the manager of slow motion
} Game;
static const Game g121 = {0x46af328, 0x6a1bb0, 0x848f8c, 0x1727760, 0x17277f0, 0x11e0b3c, 0x1623b0c, 0x1725080, 0x130c, 0x4725ba8};
static const Game g143 = {0x3a64670, 0x1b86918, 0x4640c4, 0x1d0a8e0, 0x1d0a990, 0xcdc9a8, 0x1bd0f04, 0x1d05c50, 0x1318, 0x3ada838};

enum { PARTS = 0x228, SENSOR = 0x268, PLAYER = 0x3a8 };           // an actor's components; two of them
enum { LIST = 0x31a8, NEVER = 0x290 };                            // the records in the manager; in them the switch
enum { BITS = 0x2c, CAN_DODGE = 1, HAS_DODGED = 2 };              // in a record
enum { BUSY = 0xadb, BUSY_BITS = 5, STATE = 0xadc, DODGES = 0x4000 };   // in the player component, as the node tests and sets them
enum { SLOW_KIND = 0, SLOW_TIME = 4, SLOW_ON = 8, SLOW_NEW = 9, SLOW_SIZE = 0xa, KIND_DODGE = 3 };   // in the request
enum { KINDS = 8, ENTRIES = 0x10, ENTRY_SIZE = 0x50, RATES = 0xc };   // the manager's entries, one for each kind: speeds of its layers of time
enum { DODGE_KINDS = 3, LAYERS = 16 };                            // before, during and after the choice to answer: kinds 3, 4 and 5
enum { SIDE_HOP = 8, BACKFLIP = 0xa, GUARDS = 0x41, GUARDS_WALKING = 0x42 };        // what Link does (link_verbs)

static uint64_t pointer(uint64_t base, uint64_t offset) {
    uint64_t p;
    return base && plat_mem_read(base + offset, &p, sizeof p) ? p : 0;
}

// What the hop's node does for a perfect dodge; 0 when one of its conditions fails
static int give(Cpu *c, const Game *g, uint64_t link, uint64_t player, uint64_t record, int kind) {
    if (*(uint8_t *)(player + BUSY) & BUSY_BITS || rt_call(c, MOD_MAIN_BASE + g->slowed, 1, player) & 1) return 0;
    if (!(rt_call(c, MOD_MAIN_BASE + (kind == SIDE_HOP ? g->side : g->back), 1, link) & 1)) return 0;
    uint64_t attacker = rt_call(c, MOD_MAIN_BASE + g->attacker, 1, record), slow = player + g->slow;
    *(uint32_t *)(slow + SLOW_KIND) = KIND_DODGE;
    *(float *)(slow + SLOW_TIME) = -1;
    *(uint8_t *)(slow + SLOW_ON) = 1;
    *(uint8_t *)(slow + SLOW_NEW) = 1;
    rt_call(c, MOD_MAIN_BASE + g->dodged, 2, player, attacker);
    *(uint32_t *)(player + STATE) |= DODGES;
    rt_call(c, MOD_MAIN_BASE + g->note, 1, (uint64_t)7);
    return 1;
}

// With slowdown 0 the kinds of slow motion that belong to a dodge run at nearly the normal speed; with 1 they get back what
// the game gave them.
static void slow_rates(const Game *g, int slowdown) {
    static const float ALMOST = .999f;
    static uint64_t changed;                       // the entries with our speeds
    static float kept[DODGE_KINDS][LAYERS];        // the game's, where ours are in
    if (slowdown && !changed) return;
    uint64_t manager = pointer(MOD_MAIN_BASE, g->rates), entries = pointer(manager, ENTRIES);
    uint32_t kinds = 0;
    if (entries != changed) changed = 0, memset(kept, 0, sizeof kept);
    if (!entries || !plat_mem_read(manager + KINDS, &kinds, sizeof kinds) || kinds < KIND_DODGE + DODGE_KINDS ||
        !plat_mem_readable(entries + KIND_DODGE * ENTRY_SIZE, DODGE_KINDS * ENTRY_SIZE)) return;
    for (int k = 0; k < DODGE_KINDS; k++) {
        float *rates = (float *)(entries + (uint64_t)(KIND_DODGE + k) * ENTRY_SIZE + RATES);
        for (int i = 0; i < LAYERS; i++) {
            if (slowdown) {
                if (kept[k][i] > 0) rates[i] = kept[k][i], kept[k][i] = 0;
            } else if (rates[i] > 0 && rates[i] < ALMOST) kept[k][i] = rates[i], rates[i] = ALMOST;
        }
    }
    changed = slowdown ? 0 : entries;
}

static void dodge_frame(Cpu *c) {
    static DodgeWindow d;
    static uint64_t shut;   // the switch, while it is on because of the setting
    const Game *g = rt_game_version == 121 ? &g121 : rt_game_version == 143 ? &g143 : NULL;
    double share = cfg_double("TOTK_DODGE_WINDOW") / 100;
    int slowdown = cfg_bool("TOTK_DODGE_SLOWDOWN");
    if (!g) return;
    slow_rates(g, slowdown);
    if (share == 1 && !shut) return;

    uint64_t manager = pointer(MOD_MAIN_BASE, g->manager), never = manager ? manager + LIST + NEVER : 0;
    uint64_t link = frame_player_actor(), parts = pointer(link, PARTS), player = pointer(parts, PLAYER), sensor = pointer(parts, SENSOR);
    int64_t now = frame_step_world_us();
    uint32_t verb[2];
    if (shut && shut != never) shut = 0;   // that manager is gone
    if (!never || !plat_mem_readable(never, 1) || !player || !sensor || now < 0 || !link_verbs(verb) || !plat_mem_readable(player + g->slow, SLOW_SIZE)) {
        if (shut) *(uint8_t *)shut = 0, shut = 0;
        return;
    }
    uint64_t record = rt_call(c, MOD_MAIN_BASE + g->record, 1, sensor);
    int bits = record ? *(uint8_t *)(record + BITS) : 0;
    int hop = verb[0] == SIDE_HOP || verb[0] == BACKFLIP ? (int)verb[0] : 0;
    switch (dodge_window_step(&d, now, share, hop, bits & CAN_DODGE)) {
    case DODGE_SHUT:
        if (!*(uint8_t *)never) *(uint8_t *)never = 1, shut = never;
        break;
    case DODGE_GIVE:
        if (bits & HAS_DODGED) d.fresh = 0;
        else if ((hop || verb[0] == GUARDS || verb[0] == GUARDS_WALKING) && give(c, g, link, player, record, d.kind)) {
            d.fresh = 0;
            rt_log("perfect dodge: a hop %.2f s before the game's window counts", (double)(d.opened - d.hopped) / 1e6);
        }
        // fall through
    default:
        if (shut) *(uint8_t *)shut = 0, shut = 0;
    }
}

void dodge_window_guest(Cpu *c) {
    static PlatMutex lock = PLAT_MUTEX_INIT;   // more than one game thread reads the pad
    if (!plat_mutex_trylock(&lock)) return;
    dodge_frame(c);
    plat_mutex_unlock(&lock);
}
