// Armour preview: the piece under the cursor shown on the inventory's Link (the doll) before it is equipped.
//
// The doll is an actor of its own with its own EquipmentUser component, doll -> [+0x228] components -> [+0x230]. The
// game's equip function takes such a component, a slot (9 head, 10 upper, 11 lower), an actor name and a dye number, and
// puts that actor on; it keeps nothing in GameData, so what Link wears in the world and in the save is untouched. The game's
// re-read function dresses a slot from GameData, which is how a preview ends: the doll goes back to what Link wears.
//
// A costume puts pieces on in all three slots. The equip function sets a bit of the component for it (EU_FLAGS,
// EU_COSTUME), which the game clears again on the next frame, so it is looked at right after the call. While the bit is
// set the re-read leaves the upper and lower slots alone: read head first, a costume Link really wears dresses all three.
// After a costume all three slots are read again. So they are at the first restore after the inventory opened or Link
// changed his clothes, which tells whether what he wears is a costume. A piece tried on over a worn costume changes its
// own slot only: asked for the actors of an empty slot, the game dresses the doll in the worn costume again.
//
// Pins stay on while the cursor tries other pieces. They go on first and the piece under the cursor last, so that one
// wins its slot, and a costume under the cursor covers them all. A pinned costume needs every slot for itself, so it
// steps back while the cursor rests on another piece. It cannot be pinned together with pieces either: the newest pin
// stays (one_outfit). Which actors are costumes is learned from the bit.
//
// Two threads leave wishes here (the camera hook in the UI update, the menu's draw); the main thread applies them
// between frames. A wish has to stand for SETTLE_NS first, so running over the grid does not load every piece on the way.
#include "armor_preview.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "cfg.h"
#include "cpu.h"
#include "host.h"
#include "input.h"
#include "inv_cam.h"
#include "platform/platform.h"

#define SETTLE_NS 200000000ull   // the cursor rests this long before the doll changes
#define GONE_NS 400000000ull     // no word from the inventory for this long: it is closed
// The inventory camera also falls silent for seconds inside the inventory (the weapon tabs, while the game dresses its
// Link anew). The pins end once the game's camera is back in play, or after this long without a word.
#define PINS_GONE_NS 10000000000ull
static int in_play(void) {
    switch (input_camera_context()) {
    case INPUT_CAM_FREE_ROAM: case INPUT_CAM_AIM: case INPUT_CAM_LOCK_ON: case INPUT_CAM_ABILITY:
    case INPUT_CAM_ULTRAHAND_OBJECT: case INPUT_CAM_VEHICLE: return 1;
    default: return 0;
    }
}
#define ROWS_NS 250000000ull     // the same for the browser's rows
#define SLOT_HEAD 9
#define EU_OWNER 0x18

typedef char Names[ARMOR_PARTS][ARMOR_ACTOR];

static PlatMutex lock = PLAT_MUTEX_INIT;
static struct {
    uint64_t doll, hover_ns, rows_ns;
    Names hover, rows;
    int entry;
    ArmorPick pin[ARMOR_PARTS];
    int newest;            // the part pinned last
    ArmorPick offer[ARMOR_PARTS];
    int offered;           // offer waits for the inventory
    ArmorPick shown[ARMOR_PARTS];   // now_on.shown for other threads (tell)
    int costume, worn_costume;      // the shown piece that is a costume, -1 none; Link wears one
} wish = {.costume = -1};

// The main thread's: what the doll was given.
static struct {
    uint64_t doll;
    ArmorPick shown[ARMOR_PARTS];   // pieces put on for show, "" as worn
    ArmorPick want[ARMOR_PARTS];    // the wish last seen, waiting to settle
    uint64_t since;        // when it was first seen
    int due;
    int costume;           // a costume is on for show
    int known, worn_costume;   // whether Link wears a costume, once known, for the clothes in `worn`
    int32_t worn[ARMOR_PARTS];
    int last;              // the part under the cursor, put on after the pins; -1 none
    uint64_t told;         // the doll whose component could not be read was logged
} now_on;

static int read_ok(uint64_t a, void *out, size_t n) { return a >= 0x100000000ull && plat_mem_read(a, out, n); }
static uint64_t read_ptr(uint64_t a) {
    uint64_t p = 0;
    return read_ok(a, &p, sizeof p) ? p : 0;
}

void armor_preview_hover(uint64_t doll, int part, const char *actor, int entry) {
    plat_mutex_lock(&lock);
    wish.doll = doll;
    wish.hover_ns = plat_now_ns();
    memset(wish.hover, 0, sizeof wish.hover);
    wish.entry = entry;
    if (part >= 0 && part < ARMOR_PARTS && actor) snprintf(wish.hover[part], ARMOR_ACTOR, "%s", actor);
    plat_mutex_unlock(&lock);
}

void armor_preview_rows(const Names names) {
    plat_mutex_lock(&lock);
    memcpy(wish.rows, names, sizeof wish.rows);
    wish.rows_ns = plat_now_ns();
    plat_mutex_unlock(&lock);
}

static int rows_up(uint64_t t) { return wish.rows_ns && t - wish.rows_ns < ROWS_NS; }

int armor_preview_row_part(void) {
    plat_mutex_lock(&lock);
    int part = -1;
    if (rows_up(plat_now_ns())) {
        int n = 0;
        for (int p = 0; p < ARMOR_PARTS; p++)
            if (wish.rows[p][0]) part = p, n++;
        if (n > 1) part = ARMOR_PARTS;
    }
    plat_mutex_unlock(&lock);
    return part;
}

static int hover_part(void) {
    for (int p = 0; p < ARMOR_PARTS; p++)
        if (wish.hover[p][0]) return p;
    return -1;
}

static int pinned(int p) {
    return p >= 0 && wish.pin[p].entry == wish.entry && !strcmp(wish.pin[p].actor, wish.hover[p]);
}

void armor_preview_pin(void) {
    plat_mutex_lock(&lock);
    int p = hover_part();
    if (p >= 0 && plat_now_ns() - wish.hover_ns < GONE_NS) {
        int off = pinned(p);
        memset(&wish.pin[p], 0, sizeof wish.pin[p]);
        if (!off) {
            memcpy(wish.pin[p].actor, wish.hover[p], ARMOR_ACTOR);
            wish.pin[p].entry = wish.entry, wish.pin[p].dye = ARMOR_DYE_NONE;
            wish.newest = p;
        }
        rt_log("armor preview: %s %s", wish.hover[p], off ? "unpinned" : "pinned");
    }
    plat_mutex_unlock(&lock);
}

void armor_preview_unpin(void) {
    plat_mutex_lock(&lock);
    memset(wish.pin, 0, sizeof wish.pin);
    plat_mutex_unlock(&lock);
}

void armor_preview_offer(const ArmorPick pick[ARMOR_PARTS]) {
    plat_mutex_lock(&lock);
    memcpy(wish.offer, pick, sizeof wish.offer);
    wish.offered = 1;
    plat_mutex_unlock(&lock);
}

int armor_preview_look(char actor[ARMOR_PARTS][ARMOR_ACTOR], int dye[ARMOR_PARTS]) {
    int any = 0;
    plat_mutex_lock(&lock);
    for (int p = 0; p < ARMOR_PARTS; p++) any |= wish.shown[p].actor[0] != 0;
    for (int p = 0; any && p < ARMOR_PARTS; p++) {
        // a costume dresses all three slots: on for show it covers the worn pieces, and a worn one is left out
        if (wish.costume >= 0 ? p != wish.costume : !wish.shown[p].actor[0]) {
            if (wish.costume >= 0 || wish.worn_costume) memset(actor[p], 0, ARMOR_ACTOR), dye[p] = 0;
            continue;
        }
        memcpy(actor[p], wish.shown[p].actor, ARMOR_ACTOR), dye[p] = wish.shown[p].dye + 1;
    }
    plat_mutex_unlock(&lock);
    return any;
}

int armor_preview_pinned(ArmorPick out[ARMOR_PARTS]) {
    int n = 0;
    plat_mutex_lock(&lock);
    memcpy(out, wish.pin, sizeof wish.pin);
    plat_mutex_unlock(&lock);
    for (int p = 0; p < ARMOR_PARTS; p++) n += out[p].actor[0] != 0;
    return n;
}

void armor_preview_equip(void) {
    int here;
    if (armor_preview_pins(&here)) armor_sets_pins();
}

unsigned armor_preview_pins(int *here) {
    plat_mutex_lock(&lock);
    unsigned mask = 0;
    for (int p = 0; p < ARMOR_PARTS; p++) mask |= (unsigned)(wish.pin[p].actor[0] != 0) << p;
    *here = pinned(hover_part());
    plat_mutex_unlock(&lock);
    return mask;
}

// The costumes seen so far, the main thread's. A forgotten one is learned again when it goes on.
static struct { char actor[16][ARMOR_ACTOR]; unsigned n; } costumes;
int armor_preview_is_costume(const char *actor) {
    for (int i = 0; i < 16; i++)
        if (!strcmp(costumes.actor[i], actor)) return 1;
    return 0;
}

// Pins that cannot be worn together: a costume pinned last drops the pieces, a piece pinned last drops the costume. Done
// on the main thread and not at the press, since a costume may be known as one only after it went on. Under the lock.
static void one_outfit(void) {
    int alone = armor_preview_is_costume(wish.pin[wish.newest].actor);
    for (int p = 0; p < ARMOR_PARTS; p++)
        if (p != wish.newest && wish.pin[p].actor[0] && (alone || armor_preview_is_costume(wish.pin[p].actor)))
            memset(&wish.pin[p], 0, sizeof wish.pin[p]);
}

static void tell(void) {
    plat_mutex_lock(&lock);
    memcpy(wish.shown, now_on.shown, sizeof wish.shown);
    wish.costume = -1, wish.worn_costume = now_on.worn_costume;
    for (int p = 0; p < ARMOR_PARTS; p++)
        if (now_on.shown[p].actor[0] && armor_preview_is_costume(now_on.shown[p].actor)) wish.costume = p;
    plat_mutex_unlock(&lock);
}

static _Atomic int held;
int armor_preview_held(void) { return atomic_load(&held); }

static int any(const ArmorPick *n) { return n[0].actor[0] || n[1].actor[0] || n[2].actor[0]; }

// The doll's EquipmentUser; 0 when it is not the doll's own.
static uint64_t doll_eu(uint64_t doll) {
    uint64_t eu = read_ptr(read_ptr(doll + 0x228) + 0x230);
    uint64_t flags;
    return eu && read_ptr(eu + EU_OWNER) == doll && read_ok(eu + EU_FLAGS, &flags, sizeof flags) ? eu : 0;
}

int armor_preview_due(ArmorPick out[ARMOR_PARTS]) {
    uint64_t t = plat_now_ns(), doll;
    ArmorPick want[ARMOR_PARTS];
    memset(want, 0, sizeof want);   // the picks are compared whole
    plat_mutex_lock(&lock);
    int open = wish.hover_ns && t - wish.hover_ns < GONE_NS;
    doll = open ? wish.doll : 0;
    int rows = rows_up(t), on = open && cfg_bool("TOTK_ARMOR_PREVIEW"), last = on && !rows ? hover_part() : -1;
    const int setting = cfg_bool("TOTK_ARMOR_PREVIEW"), quiet = open || !setting || !wish.hover_ns || in_play() ||
                                                                t - wish.hover_ns >= PINS_GONE_NS;
    if (!on && quiet && any(wish.pin)) {
        rt_log("armor preview: pins end, %s", !wish.hover_ns ? "no inventory yet" : !setting ? "try on is off" : "the inventory is closed");
        memset(wish.pin, 0, sizeof wish.pin);
    }
    if (on && wish.offered) {
        memcpy(wish.pin, wish.offer, sizeof wish.pin);
        wish.offered = 0;
        for (int p = 0; p < ARMOR_PARTS; p++)
            if (wish.pin[p].actor[0]) wish.newest = p;
    }
    one_outfit();
    for (int p = 0; on && p < ARMOR_PARTS; p++) {
        const char *name = rows ? wish.rows[p] : wish.hover[p];
        if (!rows && p != last && wish.pin[p].actor[0] && (last < 0 || !armor_preview_is_costume(wish.pin[p].actor))) want[p] = wish.pin[p];
        if (!name[0]) continue;
        strncpy(want[p].actor, name, ARMOR_ACTOR - 1);
        want[p].entry = rows ? -1 : wish.entry, want[p].dye = ARMOR_DYE_NONE;
    }
    plat_mutex_unlock(&lock);
    if (doll != now_on.doll) {
        // The inventory closed or made another doll. One that is still there goes back to the worn outfit; a new
        // doll is dressed by the game.
        if (any(now_on.shown) && inv_doll() == now_on.doll) {
            memset(now_on.want, 0, sizeof now_on.want);
            memcpy(out, now_on.want, sizeof now_on.want);
            return now_on.due = 1;
        }
        if (any(now_on.shown) || doll) rt_log("armor preview: the inventory's Link is %s", doll ? "new" : "gone");
        memset(&now_on.shown, 0, sizeof now_on.shown);
        atomic_store(&held, 0);
        memset(&now_on.want, 0, sizeof now_on.want);
        now_on.doll = doll, now_on.since = t, now_on.due = 0;
        now_on.costume = now_on.known = now_on.worn_costume = 0;
        tell();
    }
    if (!doll) return 0;
    if (memcmp(want, now_on.want, sizeof want)) {
        memcpy(now_on.want, want, sizeof want);
        now_on.since = t, now_on.due = 1, now_on.last = last;
    }
    memcpy(out, now_on.want, sizeof now_on.want);
    return now_on.due && t - now_on.since >= SETTLE_NS;
}

static int same(const ArmorPick *a, const ArmorPick *b) { return !strcmp(a->actor, b->actor) && a->dye == b->dye; }

// The doll back in what Link wears. 1 when that is a costume: its pieces have to land before others go on over them, so
// the wish is looked at again after another SETTLE_NS.
static int reread_all(Cpu *c, const ArmorPreviewGame *g, uint64_t eu, _Atomic uint64_t *flags) {
    atomic_fetch_and(flags, ~EU_COSTUME);
    for (int p = 0; p < ARMOR_PARTS; p++) rt_call(c, g->eu_reread, 2, eu, (uint64_t)(SLOT_HEAD + p));
    memset(now_on.shown, 0, sizeof now_on.shown);
    now_on.costume = 0, now_on.known = 1, now_on.worn_costume = (atomic_load(flags) & EU_COSTUME) != 0;
    if (now_on.worn_costume) now_on.due = 1, now_on.since = plat_now_ns();
    return now_on.worn_costume;
}

void armor_preview_apply(Cpu *c, const ArmorPreviewGame *g, const ArmorPick want[ARMOR_PARTS]) {
    now_on.due = 0;
    uint64_t doll = now_on.doll, eu = inv_doll() == doll ? doll_eu(doll) : 0;
    if (!eu) {
        if (now_on.told != doll) rt_log("armor preview: the inventory's Link has no equipment component to read");
        now_on.told = doll;
        memset(now_on.shown, 0, sizeof now_on.shown);
        atomic_store(&held, 0);
        tell();
        return;
    }
    if (memcmp(now_on.worn, g->worn, sizeof now_on.worn)) {
        memcpy(now_on.worn, g->worn, sizeof now_on.worn);
        now_on.known = now_on.worn_costume = 0;
    }
    _Atomic uint64_t *flags = (_Atomic uint64_t *)(uintptr_t)(eu + EU_FLAGS);
    int had = any(now_on.shown), change = 0, back = 0;
    for (int p = 0; p < ARMOR_PARTS; p++) {
        back |= now_on.shown[p].actor[0] && !want[p].actor[0];
        change |= !same(&want[p], &now_on.shown[p]);
    }
    if ((now_on.costume && change) || (back && (!now_on.known || now_on.worn_costume)))
        if (reread_all(c, g, eu, flags) && any(want)) {
            tell();
            return;
        }
    for (int p = 0; p < ARMOR_PARTS; p++)
        if (now_on.shown[p].actor[0] && !want[p].actor[0]) {
            rt_call(c, g->eu_reread, 2, eu, (uint64_t)(SLOT_HEAD + p));
            memset(&now_on.shown[p], 0, sizeof now_on.shown[p]);
        }
    for (int k = 0; k < ARMOR_PARTS; k++) {
        int p = now_on.last < 0 ? k : (now_on.last + 1 + k) % ARMOR_PARTS;   // the piece under the cursor last
        if (!want[p].actor[0] || same(&want[p], &now_on.shown[p])) continue;
        // the game takes the name as a SafeString: a pointer to the text's pointer. Guest addresses are host addresses.
        static char name[ARMOR_ACTOR];
        static _Alignas(16) uint64_t text;
        memcpy(name, want[p].actor, sizeof name);
        text = (uint64_t)(uintptr_t)name;
        atomic_fetch_and(flags, ~EU_COSTUME);
        uint64_t ok = rt_call(c, g->equip, 6, eu, (uint64_t)(SLOT_HEAD + p), (uint64_t)(uintptr_t)&text,
                              (uint64_t)(uint32_t)want[p].dye,
                              (uint64_t)0, (uint64_t)1);
        rt_log("armor preview: %s (dye %d) %s", name, want[p].dye, ok & 1 ? "shown" : "refused by the game");
        now_on.shown[p] = want[p];
        if (atomic_load(flags) & EU_COSTUME) {
            now_on.costume = 1;
            // a pinned one steps back at the next look
            if (!armor_preview_is_costume(name)) memcpy(costumes.actor[costumes.n++ % 16], name, sizeof name);
        }
    }
    atomic_store(&held, any(now_on.shown));
    tell();
    if (had && !any(now_on.shown)) rt_log("armor preview: back to the worn outfit");
}
