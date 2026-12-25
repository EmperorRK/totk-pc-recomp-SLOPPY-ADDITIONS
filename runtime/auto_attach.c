// Auto-attach (TOTK_AUTO_ATTACH, the Gear row "Auto-attach to arrows"): the material last attached to an arrow goes on
// the next arrow by itself, until the player picks another one, takes it off, or the pouch has none left.
//
// The game attaches a material through one function, the quick menu's pick: use_item(pouch manager, pouch index, kind),
// 1.2.1 main+0x19af024, 1.4.3 main+0x20afab4. With the bow out it sends the player's EquipmentUser a request that names
// the material; the EquipmentUser hands it to the bow (main+0x124024c / main+0xe26170), which makes the material's
// actor, and the pouch gives one up when that actor is bound to the arrow. Putting the bow away gives an unused one
// back. Without the bow out the same call puts the material in Link's hands instead, so it is only made while the
// game's own test for that choice (can_attach) holds. The set `auto_attach` has four sites:
//   PICK   where the EquipmentUser takes a request to the bow: the name in it, empty when the material comes off.
//   BOUND  where the player's hold step puts the made material on the arrow (main+0x1736958 / main+0x1d1f7bc).
//   SHOT   in the EquipmentUser's step after an arrow left the bow (main+0x15d65bc / main+0x1b78bb0), which also takes
//          the arrow from the pouch. Lowering the bow without a shot keeps the material on it and does not come here.
//   FRAME  in the sead main loop, between frames, the instruction after the armor sets' site (runtime/armor_sets.c):
//          makes the call for the next arrow. The game counts, shows and refunds the material as after a pick by hand.
// The hold step deletes a made material that is not on the arrow yet when it ends (main+0x15c4708 / main+0x1b64b58).
// A bow that shoots several arrows at once ends it some frames after the shot, so a request made in between is lost:
// FRAME makes it again when the bow has no made material left and BOUND did not come.
//
// A while aiming (ZR held) takes the material off and puts the last one on again, without the quick menu. Off is what the
// menu does for its plain arrow: take_off(pouch manager, kind, the kind's equipped index, -1, 0, 1), 1.2.1 main+0x1a699c8,
// 1.4.3 main+0x20a9a28, whose request PICK sees with an empty name. On is the next arrow's request. The press still reaches
// the game. On a horse A is the spur, and with a direction held the quick menu is open: neither counts.
#include <stdint.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "input.h"
#include "input_map.h"
#include "layout.h"
#include "platform/platform.h"

#if __has_include("patches.h")
#include "patches.h"
#endif

#ifdef RT_PATCH_PAGE

#define HOST_SHOT (RT_PATCH_PAGE + 0xe40)
#define HOST_BOUND (RT_PATCH_PAGE + 0xe50)
#define HOST_FRAME (RT_PATCH_PAGE + 0xf00)
#define HOST_PICK (RT_PATCH_PAGE + 0xf10)

#define KIND_ARROW 2            // the pouch's kinds of items
#define KIND_MATERIAL 5
#define EU_REQUEST_NAME 0x298   // EquipmentUser: the request's item name, a char pointer
#define EU_REQUEST_KIND 0x338
#define EU_SHOT_FLAGS 0x960     // the word the SHOT site stores
#define BOW_MADE 0x2b8          // the bow's component: the handle of the made material, 0 for none
#define PM_WAITING 0x1fcbc      // pouch manager: a byte, 1 while a request is under way
#define ITEMS 0x4290322eu       // GameData: a kind's items, and in each its name and count
#define ITEM_NAME 0x25efa387u
#define ITEM_COUNT 0x22344481u
#define EQUIPPED 0x90b81999u    // the index of a kind's equipped item
#define LIST_MAX 2048
#define SETTLE_FRAMES 3         // from the shot, the bow coming out or the last request to the next one
#define PRESS_FRAMES 30         // a press waits this long for a request under way
#define ACTOR_PARTS 0x228       // the player's actor: its components, and among them the rider's
#define PART_RIDER 0x410
#define RIDER_STATE 0x38        // 1 while he rides
#define TRIES 20                // requests for one arrow, so a material the game cannot make is not asked for forever

// The game's functions and data, per version; the GameData calls are those of runtime/armor_sets.c
static const struct Game {
    uint64_t pouch_mgr, gmd_slot, element, get_string, get_int, can_attach, use_item, take_off;
} g143 = {0x3a81678, 0x395dff0, 0x0282ed8, 0x06e8e88, 0x019f9d4, 0x0711000, 0x20afab4, 0x20a9a28},
  g121 = {0x46cbc98, 0x462e3d8, 0x0942fe8, 0x0d44600, 0x0882864, 0x0ce4b10, 0x19af024, 0x1a699c8};
static const struct Game *game;
#define G(a) (MOD_MAIN_BASE + (a))

static PlatMutex lock = PLAT_MUTEX_INIT;   // the sites run on different game threads
static char material[64];                  // the material to attach again, "" for none
static char kept[64];                      // the last one picked, for the button to put on again
static unsigned picks, shots, bounds;      // requests, shots and materials put on an arrow, as seen
static uint64_t bow;                       // the component of the bow the last request went to

// TOTK_AUTO_ATTACH_LOG=1 (environment only): each request, shot and call
static int trace(void) {
    static int on = -1;
    if (on < 0) { const char *v = cfg_get("TOTK_AUTO_ATTACH_LOG"); on = v && !strcmp(v, "1"); }
    return on;
}

static uint64_t player_equipment(void) {
    uint64_t pm = LD64(G(game->pouch_mgr));
    return pm ? LD64(pm + 0x480) : 0;
}

static void host_pick(Cpu *c) {
    uint64_t eu = c->x[19], name = LD64(eu + EU_REQUEST_NAME);
    c->x[8] = name;   // the original ldr x8, [x19, #0x298]
    if (eu != player_equipment()) return;
    const char *s = (const char *)(uintptr_t)name;
    size_t n = LD32(eu + EU_REQUEST_KIND) == KIND_MATERIAL ? strnlen(s, sizeof material) : 0;
    if (n == sizeof material) n = 0;
    plat_mutex_lock(&lock);
    memcpy(material, s, n), material[n] = 0;
    if (n) memcpy(kept, material, sizeof kept);
    picks++, bow = c->x[0];
    plat_mutex_unlock(&lock);
    if (trace()) rt_log("auto attach: request for '%.*s'", (int)n, s);
}

static void host_bound(Cpu *c) {
    c->x[1] = 1;   // the original mov w1, #1
    if (c->x[20] != player_equipment()) return;
    plat_mutex_lock(&lock);
    bounds++;
    plat_mutex_unlock(&lock);
    if (trace()) rt_log("auto attach: on the arrow");
}

// 1 when the bow holds no made material: the last request's one went on the arrow or was deleted
static int bow_empty(uint64_t component) {
    uint64_t made = 0;
    return component && plat_mem_read(component + BOW_MADE, &made, sizeof made) && !made;
}

static void host_shot(Cpu *c) {
    uint64_t eu = c->x[19];
    ST32(eu + EU_SHOT_FLAGS, (uint32_t)c->x[8]);   // the original str w8, [x19, #0x960]
    if (eu != player_equipment()) return;
    plat_mutex_lock(&lock);
    shots++;
    plat_mutex_unlock(&lock);
    if (trace()) rt_log("auto attach: shot");
}

static uint64_t scratch[8];   // the calls' results, FRAME only: +0 an item's handle, +0x20 a value
#define SCRATCH ((uint64_t)(uintptr_t)scratch)

static uint64_t pouch(uint64_t pm, int kind) {
    uint32_t copy = LD32(pm + 0x188);
    return pm + 8 + (copy < 2 ? copy : 0) * 0xc0 + 16 * (uint64_t)kind;
}

static int item(Cpu *c, uint64_t mgr, uint64_t list, int i) {
    memset(scratch, 0, sizeof scratch);
    return (int)(rt_call(c, G(game->element), 5, mgr, SCRATCH, list, (uint64_t)ITEMS, (uint64_t)i) & 1);
}

static int read_int(Cpu *c, uint64_t mgr, uint64_t from, uint32_t field) {
    ST32(SCRATCH + 0x20, 0xffffffffu);
    return rt_call(c, G(game->get_int), 4, mgr, SCRATCH + 0x20, from, (uint64_t)field) & 1 ? (int)LD32(SCRATCH + 0x20) : -1;
}

static int arrows_left(Cpu *c, uint64_t pm, uint64_t mgr) {
    uint64_t list = pouch(pm, KIND_ARROW);
    int i = read_int(c, mgr, list, EQUIPPED);
    return i >= 0 && item(c, mgr, list, i) && read_int(c, mgr, SCRATCH, ITEM_COUNT) > 0;
}

// The material's index in the pouch, which changes as the pouch does; -1 when none is left
static int find_material(Cpu *c, uint64_t pm, uint64_t mgr, const char *want) {
    uint64_t list = pouch(pm, KIND_MATERIAL);
    for (int i = 0; i < LIST_MAX && item(c, mgr, list, i); i++) {
        if (!(rt_call(c, G(game->get_string), 4, mgr, SCRATCH + 0x20, SCRATCH, (uint64_t)ITEM_NAME) & 1)) continue;
        const char *s = (const char *)(uintptr_t)LD64(SCRATCH + 0x20);
        if (s && !strcmp(s, want)) return i;
    }
    return -1;
}

static int riding(uint64_t eu) {
    uint64_t actor = 0, parts = 0, rider = 0;
    uint32_t state = 0;
    return plat_mem_read(eu + 0x18, &actor, 8) && actor && plat_mem_read(actor + ACTOR_PARTS, &parts, 8) && parts &&
           plat_mem_read(parts + PART_RIDER, &rider, 8) && rider && plat_mem_read(rider + RIDER_STATE, &state, 4) && state == 1;
}

// A fresh press of A while ZR is held, by the buttons the game got
static int aim_press(void) {
    static uint64_t before;
    uint64_t b = input_buttons_last(), fresh = b & ~before;
    before = b;
    const uint64_t directions = 1ull << B_UP | 1ull << B_DOWN | 1ull << B_LEFT | 1ull << B_RIGHT;
    return (fresh >> B_A & 1) && (b >> B_ZR & 1) && !(b & directions);
}

static void take_off(Cpu *c, uint64_t pm, uint64_t mgr) {
    int equipped = read_int(c, mgr, pouch(pm, KIND_MATERIAL), EQUIPPED);
    rt_call(c, G(game->take_off), 6, pm, (uint64_t)KIND_MATERIAL, (uint64_t)(uint32_t)equipped, (uint64_t)0xffffffffu,
            (uint64_t)0, (uint64_t)1);
}

static void step(Cpu *c) {
    static unsigned pick_seen, shot_seen, bound_seen, age, tries;
    static int loaded;   // the arrow on the bow has had its request, by hand or from here
    static int waiting;  // and the material is not on it yet
    static int press;    // frames left for a press of the button to take effect, 0 for none
    char want[sizeof material];
    plat_mutex_lock(&lock);
    memcpy(want, material, sizeof want);
    unsigned p = picks, s = shots, b = bounds;
    uint64_t component = bow;
    plat_mutex_unlock(&lock);
    if (p != pick_seen) pick_seen = p, loaded = waiting = 1, age = 0;
    if (b != bound_seen) bound_seen = b, waiting = 0;
    if (s != shot_seen) shot_seen = s, loaded = 0, age = tries = 0;
    if (aim_press()) press = PRESS_FRAMES;
    else if (press) press--;
    if (!want[0] && !press) return;
    uint64_t pm = LD64(G(game->pouch_mgr)), slot = LD64(G(game->gmd_slot)), mgr = slot ? LD64(slot) : 0;
    if (!pm || !mgr || !LD64(pm + 0x480)) { loaded = press = 0, age = tries = 0; return; }
    if (!(rt_call(c, G(game->can_attach), 0) & 1)) {   // put away: the game took it off
        loaded = press = 0, age = tries = 0;
        return;
    }
    if (press && !LD8(pm + PM_WAITING)) {
        press = 0;
        if (riding(LD64(pm + 0x480))) {
            if (trace()) rt_log("auto attach: button, riding");
        } else if (want[0]) {
            if (trace()) rt_log("auto attach: button, %s off", want);
            plat_mutex_lock(&lock);
            if (picks == p) material[0] = 0;
            plat_mutex_unlock(&lock);
            take_off(c, pm, mgr);
            return;
        } else {   // on again: the request below makes it
            plat_mutex_lock(&lock);
            if (picks == p) memcpy(material, kept, sizeof material);
            memcpy(want, material, sizeof want);
            plat_mutex_unlock(&lock);
            loaded = waiting = 0, tries = 0, age = SETTLE_FRAMES;
            if (trace()) rt_log("auto attach: button, %s on", want[0] ? want : "nothing");
        }
    }
    if (!want[0]) return;
    if (++age < SETTLE_FRAMES) return;
    // deleted before it was on the arrow
    if (loaded && waiting && tries < TRIES && bow_empty(component)) loaded = 0;
    if (loaded || LD8(pm + PM_WAITING) || !arrows_left(c, pm, mgr)) return;
    int i = find_material(c, pm, mgr, want);
    if (trace()) rt_log("auto attach: %s again, pouch index %d, %d left", want, i, i < 0 ? 0 : read_int(c, mgr, SCRATCH, ITEM_COUNT));
    if (i >= 0) {
        loaded = waiting = 1, age = 0, tries++;
        rt_call(c, G(game->use_item), 3, pm, (uint64_t)i, (uint64_t)KIND_MATERIAL);
        return;
    }
    plat_mutex_lock(&lock);
    if (picks == p) material[0] = 0;
    plat_mutex_unlock(&lock);
}

static void host_frame(Cpu *c) {
    c->x[8] = LD64(c->x[8] + 0xe0);   // the original ldr x8, [x8, #0xe0]
    uint64_t keep[19];                // the loop's call takes x0 and x8
    memcpy(keep, c->x, sizeof keep);
    step(c);
    memcpy(c->x, keep, sizeof keep);
}

__attribute__((constructor)) static void auto_attach_register(void) {
    game = rt_game_version == 143 ? &g143 : rt_game_version == 121 ? &g121 : 0;
    if (!game) return;
    rt_register_host(HOST_FRAME, host_frame);
    rt_register_host(HOST_PICK, host_pick);
    rt_register_host(HOST_SHOT, host_shot);
    rt_register_host(HOST_BOUND, host_bound);
}

#endif
