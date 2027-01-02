// Swapping for a weapon, bow or shield on the ground while its pouch is full (TOTK_FULL_POUCH_SWAP, patch set full_pouch).
//
// A treasure chest lets the player drop something for what is in it when the pouch is full. A thing on the ground only says
// that there is no room. The game picks things up in one function (main+0x1628c08 of 1.2.1, main+0x1bd80b8 of 1.4.3): the first
// of its kind starts the event DmF_SY_Get, which shows its card, and any other goes straight into the pouch. Both first ask
// whether it fits. The event gets the chest's swap screen (full_pouch_flow.c), and the two places here send a weapon, bow or
// shield that finds its pouch full into that event:
//   host_card   does this thing show its card? yes as well when only the full pouch is in the way
//   host_fits   the question in front of the event: the same answer, as the event asks again itself
// From there on it is all the game's own: the event puts the thing in the pouch once there is room, or leaves it on the ground.
#include "full_pouch.h"

#include <stdint.h>

#include "cfg.h"
#include "full_pouch_flow.h"
#include "game_files.h"
#include "host.h"
#include "patch_sets.h"

#if __has_include("patches.h")
#include "layout.h"
#include "patches.h"
#endif

#ifdef RT_PATCH_PAGE

static int set(void) { return rt_patch_set("full_pouch"); }

static int change(uint8_t **data, size_t *n, void *unused) {
    (void)unused;
    const char *why = "";
    if (full_pouch_flow(data, n, &why)) return 1;
    rt_log("full pouch: the event for picking things up is not the game's (%s)", why);
    return 0;
}

int full_pouch_build(const void *in, size_t n, const void *zsdic, size_t zsdic_n, void **out, size_t *out_n) {
    *out = NULL;
    if (!in) return rt_patch_enabled(set());
    return zs_rewrite("full pouch: event", in, n, zsdic, zsdic_n, out, out_n, change, NULL);
}

void full_pouch_served(int served) {
    if (!rt_patch_enabled(set())) return;
    if (!served) rt_patch_switch(set(), 0);
    rt_log("full pouch: swapping for things on the ground is %s", served ? "on" : "off for this start");
}

// The part of an actor that picks it up
enum { ACTOR = 0x18, POUCHES = 0x38, KIND = 0x64 };
enum { WEAPON = 0, BOW = 1, SHIELD = 3 };                  // its kind
enum { ACTOR_NAME = 0x18, ACTOR_PARTS = 0x228, PART_EVENTS = 0x88 };
enum { NO_PLACE = 0 };                                     // why a thing does not fit: its pouch is full

// bool fits(pouches, name, count, why *, flag), the call the game makes at the second place
static int fits(Cpu *c, uint64_t item, int32_t *why) {
    return (int)(rt_call(c, MOD_MAIN_BASE + (RT_V143 ? 0x20ae25c : 0x1585404), 5, LD64(item + POUCHES), LD64(item + ACTOR) + ACTOR_NAME,
                         (uint64_t)1, (uint64_t)(uintptr_t)why, (uint64_t)0) & 1);
}

static int swaps(uint64_t item, int32_t why) {
    uint32_t kind = LD32(item + KIND);
    uint64_t parts = LD64(LD64(item + ACTOR) + ACTOR_PARTS);
    return why == NO_PLACE && (kind == WEAPON || kind == BOW || kind == SHIELD) && parts && LD64(parts + PART_EVENTS);
}

// For ldrb w8, [x0]; x19 is the item
static void host_card(Cpu *c) {
    uint64_t card = LD8(c->x[0]);
    int32_t why = -1;
    c->x[8] = card || (!fits(c, c->x[19], &why) && swaps(c->x[19], why));
}

// For the call of fits. Its `why` is read only when the answer is no.
static void host_fits(Cpu *c) {
    int32_t *why = (int32_t *)(uintptr_t)c->x[3];
    uint64_t item = c->x[19];
    int yes = fits(c, item, why);
    c->x[0] = (uint64_t)(yes || swaps(item, *why));
    if (!yes && c->x[0]) rt_log("full pouch: %s, asking what to drop", (const char *)(uintptr_t)LD64(LD64(item + ACTOR) + ACTOR_NAME));
}

__attribute__((constructor)) static void full_pouch_register(void) {
    rt_register_host(RT_PATCH_PAGE + 0x6b0, host_card);
    rt_register_host(RT_PATCH_PAGE + 0x6c0, host_fits);
}

#else

int full_pouch_build(const void *in, size_t n, const void *zsdic, size_t zsdic_n, void **out, size_t *out_n) {
    (void)in, (void)n, (void)zsdic, (void)zsdic_n, (void)out_n;
    *out = NULL;
    return 0;
}
void full_pouch_served(int served) { (void)served; }

#endif
