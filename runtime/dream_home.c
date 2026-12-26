// The larger Dream Home (TOTK_DREAM_HOME, "Bigger dream home"): 32 rooms at the building site in Tarrey Town in place
// of 15, with room for 128 in the object and in the save.
//
// The game keeps the house in one object, the controller of the building site (made at main+0x124cb44 of 1.2.1,
// main+0x194e684 of 1.4.3; 0x12b8 bytes). It starts with 15 room records of 0xa8 bytes at +0x20 and goes on at +0x9f8
// with the list of connections, the state of the site and the list of purchases. Nothing points at a room but its
// index: the code reaches it as controller + 0x20 + index * 0xa8.
//
// So the first 15 rooms stay where they are and the others go on the same grid behind the object: indices 32 to 144,
// the first that lies clear of it. Code that takes an index then works as it is, and the set `dream_home`
// (recomp/patches-v*.txt) changes only what counts on 15 rooms:
//   - the object's size, and INIT after its constructor, which sets up the extra records and longer lists;
//   - the ends of the loops: NEXT*, OFF*, POINTER22 and STEP* take the index over the gap;
//   - the index tests, whose last room is now 144;
//   - the places where the compiler wrote a loop out 15 times: the functions below do their work.
// The save counts rooms without the gap, 0 to 127 (slot_of and saved_of): load and save turn the indices over where a
// connection names its rooms. The room table in the save is made longer by runtime/house_schema.c, and both parts are
// on together or not at all (dream_home_schema_served): the game does not save a house whose table has another length.
// The shop has a 15 of its own in its event flow, raised to 32 by runtime/house_flow.c: more rooms do not survive building.
#include "dream_home.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "house_flow.h"
#include "house_schema.h"
#include "layout.h"

#if __has_include("patches.h")
#include "patches.h"
#endif

#ifdef RT_PATCH_PAGE

// The controller
#define ROOM 0x20
#define STRIDE 0xa8
#define FAR_FIRST 32                                              // the first index behind the object
#define SLOT_END (FAR_FIRST + HOUSE_ROOMS - HOUSE_BASE)           // 145
#define GAP (FAR_FIRST - HOUSE_BASE)
#define CONNECTIONS 0x9f8                                         // a List
#define AREA 0xcf8                                                // the building area; the four beside it at
#define AREA_BESIDE 0xd28                                         // +0xd28, 0x18 bytes each
#define SERIAL 0xe04                                              // id of the last room made
#define PURCHASES 0xec8                                           // a List
// Behind the object
#define EXT_LINK_PTRS (ROOM + SLOT_END * STRIDE)
#define EXT_LINKS (EXT_LINK_PTRS + 8 * HOUSE_LINKS)
#define LINK_NODE 8
#define EXT_PURCHASE_PTRS (EXT_LINKS + LINK_NODE * HOUSE_LINKS)
#define EXT_PURCHASES (EXT_PURCHASE_PTRS + 8 * HOUSE_ROOMS)
#define PURCHASE_NODE 0x20
#define CONTROLLER_SIZE (EXT_PURCHASES + PURCHASE_NODE * HOUSE_ROOMS)
_Static_assert(ROOM + FAR_FIRST * STRIDE >= 0x12b8, "the extra rooms lie behind the object");
_Static_assert(CONTROLLER_SIZE == 0x8b48, "the size in recomp/patches-v*.txt (main+0x124cb48, main+0x194e694)");
_Static_assert(SLOT_END == 145, "the index limits in recomp/patches-v*.txt");

// A room record. Its flags: 1 in use, 2 placed (in the building area, so part of the house)
#define R_ID 4
#define R_POS 8
#define R_ROT 0x14
#define R_TYPE 0x38
#define R_ORDINAL 0x3c      // counts the rooms of one type, so that a picture keeps to its room
#define R_ACTOR 0x40        // links to the room's actors: the finished room, the piece to build with, the picture
#define R_PIECE 0x58
#define R_PICTURE 0x80
#define LINK_ID 0x10
#define TYPES 18
#define TYPE_PICTURE 0xc

typedef struct { uint32_t n, cap; uint64_t ptrs, free, pool; } List;   // free: nodes chained by their first word

static struct { uint64_t link_valid, in_area, remove; } game;
static int refused;   // set at start, read by the menu

static uint64_t room(uint64_t ctrl, unsigned slot) { return ctrl + ROOM + (uint64_t)slot * STRIDE; }
static unsigned next(unsigned slot) { return ++slot == HOUSE_BASE ? FAR_FIRST : slot; }
#define EACH_ROOM(i) for (unsigned i = 0; i < SLOT_END; i = next(i))
static int placed(uint64_t r) { return (LD8(r) & 3) == 3; }

// A room's index in the save, and back; -1 for none
static uint32_t slot_of(uint32_t saved) { return saved < HOUSE_BASE ? saved : saved < HOUSE_ROOMS ? saved + GAP : ~0u; }
static uint32_t saved_of(uint32_t slot) {
    return slot < HOUSE_BASE ? slot : slot >= FAR_FIRST && slot < SLOT_END ? slot - GAP : ~0u;
}

static int link_valid(Cpu *c, uint64_t link) { return (int)(rt_call(c, game.link_valid, 1, link) & 1); }
static int same_link(uint64_t a, uint64_t b) { return LD32(a + LINK_ID) == LD32(b + LINK_ID); }   // main+0x685a68

static void list_make(uint64_t list, uint64_t ptrs, uint64_t nodes, uint32_t cap, uint32_t node) {
    for (uint32_t i = 0; i < cap; i++) ST64(nodes + (uint64_t)i * node, i + 1 < cap ? nodes + (uint64_t)(i + 1) * node : 0);
    List l = {0, cap, ptrs, nodes, nodes};
    memcpy((void *)(uintptr_t)list, &l, sizeof l);
}

// After the controller's constructor. An empty room holds no address of its own, so the first one is copied.
static void host_init(Cpu *c) {
    uint64_t ctrl = c->x[rt_game_version == 143 ? 19 : 20];
    for (unsigned i = FAR_FIRST; i < SLOT_END; i++)
        memcpy((void *)(uintptr_t)room(ctrl, i), (const void *)(uintptr_t)room(ctrl, 0), STRIDE);
    list_make(ctrl + CONNECTIONS, ctrl + EXT_LINK_PTRS, ctrl + EXT_LINKS, HOUSE_LINKS, LINK_NODE);
    list_make(ctrl + PURCHASES, ctrl + EXT_PURCHASE_PTRS, ctrl + EXT_PURCHASES, HOUSE_ROOMS, PURCHASE_NODE);
    rt_log("dream home: building site for %d rooms at %#llx", HOUSE_ROOMS, (unsigned long long)ctrl);
}

// int add(controller, type, float transform[3][4]): the room's id, -1 when the house is full
static void host_add(Cpu *c) {
    uint64_t ctrl = c->x[0], at = c->x[2], r = 0;
    uint32_t type = (uint32_t)c->x[1], ordinal = 0;
    uint8_t taken[HOUSE_ROOMS] = {0};
    EACH_ROOM(i) {
        uint64_t q = room(ctrl, i);
        if (!(LD8(q) & 1)) {
            if (!r) r = q;
        } else if (LD32(q + R_TYPE) == type) {
            uint32_t o = LD32(q + R_ORDINAL);
            taken[o < HOUSE_ROOMS ? o : 0] = 1;
        }
    }
    if (!r) {
        c->x[0] = 0xffffffffu;
        return;
    }
    while (ordinal < HOUSE_ROOMS - 1 && taken[ordinal]) ordinal++;
    ST8(r, LD8(r) | 1);
    ST32(r + R_TYPE, type);
    ST32(r + R_ORDINAL, ordinal);
    for (int row = 0; row < 3; row++) {
        for (int k = 0; k < 3; k++) ST32(r + R_ROT + 4 * (uint64_t)(3 * row + k), LD32(at + 4 * (uint64_t)(4 * row + k)));
        ST32(r + R_POS + 4 * (uint64_t)row, LD32(at + 4 * (uint64_t)(4 * row + 3)));
    }
    uint32_t id = LD32(ctrl + SERIAL) + 1;
    if (id == 0x7fffffff) id = 0;
    ST32(ctrl + SERIAL, id);
    ST32(r + R_ID, id);
    c->x[0] = id;
}

static uint32_t count(uint64_t ctrl) {
    uint32_t n = LD32(ctrl + PURCHASES);
    EACH_ROOM(i) n += LD8(room(ctrl, i)) & 1;
    return n;
}
static void host_count(Cpu *c) { c->x[0] = count(c->x[0]); }
// 1.4.3's step has the count inline, up to `add w1, w8, w9`
static void host_count_inline(Cpu *c) { c->x[8] = count(c->x[19]), c->x[9] = 0; }

static void host_count_type(Cpu *c) {   // int (controller, type), purchases included
    uint64_t ctrl = c->x[0], list = ctrl + PURCHASES, ptrs = LD64(list + 8);
    uint32_t type = (uint32_t)c->x[1], n = 0;
    EACH_ROOM(i) n += (LD8(room(ctrl, i)) & 1) && LD32(room(ctrl, i) + R_TYPE) == type;
    for (uint32_t i = 0; i < LD32(list); i++) n += LD32(LD64(ptrs + 8 * (uint64_t)i) + 4) == type;
    c->x[0] = n;
}

// bool ready(controller, what): every room has its actor (what 0) or its piece (1)
static void host_ready(Cpu *c) {
    uint64_t ctrl = c->x[0];
    uint32_t what = (uint32_t)c->x[1];
    int ok = 1;
    if (what <= 1)
        EACH_ROOM(i) {
            uint64_t r = room(ctrl, i);
            if ((LD8(r) & 1) && !link_valid(c, r + (what ? R_PIECE : R_ACTOR))) {
                ok = 0;
                break;
            }
        }
    c->x[0] = (uint64_t)ok;
}

static void host_picture(Cpu *c) {   // bool (controller): a placed picture room has its picture
    uint64_t ctrl = c->x[0];
    int hit = 0;
    EACH_ROOM(i) {
        uint64_t r = room(ctrl, i);
        if (placed(r) && LD32(r + R_TYPE) == TYPE_PICTURE && link_valid(c, r + R_PICTURE)) {
            hit = 1;
            break;
        }
    }
    c->x[0] = (uint64_t)hit;
}

static void host_area(Cpu *c) {   // bool (controller): a room is in the building area and in one beside it
    uint64_t ctrl = c->x[0];
    int hit = 0;
    for (unsigned i = 0; i < SLOT_END && !hit; i = next(i)) {
        if (!(LD8(room(ctrl, i)) & 1) || !(rt_call(c, game.in_area, 3, ctrl, ctrl + AREA, (uint64_t)i) & 1)) continue;
        for (int k = 0; k < 4 && !hit; k++)
            hit = (int)(rt_call(c, game.in_area, 3, ctrl, ctrl + AREA_BESIDE + 0x18 * (uint64_t)k, (uint64_t)i) & 1);
    }
    c->x[0] = (uint64_t)hit;
}

static void host_clear(Cpu *c) {   // void (controller), before the game's own code removes rooms 0 to 14
    Cpu keep = *c;
    uint64_t ctrl = c->x[0];
    for (unsigned i = FAR_FIRST; i < SLOT_END; i++)
        if (LD8(room(ctrl, i)) & 1) rt_call(c, game.remove, 2, ctrl, (uint64_t)i);
    *c = keep;
}

static void unplace(uint64_t ctrl) { EACH_ROOM(i) ST8(room(ctrl, i), LD8(room(ctrl, i)) & ~2u); }
static void host_unplace(Cpu *c) { unplace(c->x[rt_game_version == 143 ? 0 : 20]); }

// After a load: where two rooms of a type share an ordinal, that type's rooms are counted anew
static void host_renumber(Cpu *c) {
    uint64_t ctrl = c->x[19];
    for (uint32_t type = 0; type < TYPES; type++) {
        uint8_t taken[HOUSE_ROOMS] = {0};
        int twice = 0;
        uint32_t n = 0;
        for (int pass = 0; pass <= twice; pass++)
            EACH_ROOM(i) {
                uint64_t r = room(ctrl, i);
                if (!(LD8(r) & 1) || LD32(r + R_TYPE) != type) continue;
                if (pass) {
                    ST32(r + R_ORDINAL, n++);
                    continue;
                }
                uint32_t o = LD32(r + R_ORDINAL);
                uint8_t *t = &taken[o < HOUSE_ROOMS ? o : 0];
                twice |= *t, *t = 1;
            }
    }
}

// The step, starting to build: once every placed room has its piece, none counts as placed until it is built again
static void host_all_ready(Cpu *c) {
    Cpu keep = *c;
    uint64_t ctrl = c->x[19];
    int any = 0, all = 1;
    EACH_ROOM(i) if (placed(room(ctrl, i))) any = 1, all &= link_valid(c, room(ctrl, i) + R_PIECE);
    if (any && all) unplace(ctrl);
    *c = keep;
    if (rt_game_version == 143) c->x[22] = ctrl + ROOM;   // 1.4.3 keeps the first room there
}

static void host_any_placed(Cpu *c) {
    uint64_t ctrl = c->x[19];
    c->x[8] = 0;
    EACH_ROOM(i) if (placed(room(ctrl, i))) c->x[8] = 1;
    if (rt_game_version == 143) c->x[21] = ctrl + ROOM;
}

// The step, on two pieces that touch: the rooms they belong to, -1 for none
static void host_pair(Cpu *c) {
    int late = rt_game_version == 143;
    uint64_t ctrl = c->x[19], a = c->x[late ? 28 : 20], b = LD64(c->sp + (late ? 0x98 : 0x130));
    uint32_t first = ~0u, second = ~0u;
    EACH_ROOM(i) {
        uint64_t r = room(ctrl, i);
        if (!(LD8(r) & 1)) continue;
        if (same_link(r + R_PIECE, a)) first = i;
        if (same_link(r + R_PIECE, b)) second = i;
    }
    if (late) ST64(c->sp + 0x90, c->x[26]);   // 1.4.3 puts x26 aside in the code this replaces and reads it back after
    c->x[late ? 20 : 21] = first;
    c->x[late ? 23 : 28] = second;
}

static void host_match(Cpu *c) {   // is x28 the piece of a room
    uint64_t ctrl = c->x[19];
    c->x[0] = 0;
    EACH_ROOM(i) if ((LD8(room(ctrl, i)) & 1) && same_link(room(ctrl, i) + R_PIECE, c->x[28])) c->x[0] = 1;
}

// The picture room with this ordinal, ~0 for none; the functions that get it test the index
static uint32_t find_picture(uint64_t ctrl, uint32_t ordinal) {
    EACH_ROOM(i) {
        uint64_t r = room(ctrl, i);
        if ((LD8(r) & 1) && LD32(r + R_TYPE) == TYPE_PICTURE && LD32(r + R_ORDINAL) == ordinal) return i;
    }
    return ~0u;
}
static void host_find20(Cpu *c) {
    uint32_t ordinal = (uint32_t)c->x[19];
    c->x[0] = c->x[20], c->x[1] = find_picture(c->x[20], ordinal), c->x[2] = ordinal;
}
static void host_find19(Cpu *c) {
    uint32_t i = find_picture(c->x[19], (uint32_t)c->x[1]);
    if (rt_game_version == 143) c->x[8] = c->x[19] + ROOM, c->x[9] = i;
    else c->x[8] = i;
}

// A connection's room at load, when the rooms are in. A start without the larger house drops the rooms past 15 but
// saves their connections again: one to an empty room is left out, or the next room made there would have it.
static uint64_t loaded_room(uint64_t ctrl, uint32_t saved) {
    uint32_t slot = slot_of(saved);
    return slot >= FAR_FIRST && slot != ~0u && !(LD8(room(ctrl, slot)) & 1) ? ~0u : slot;
}
// x19 is the controller on 1.4.3 and its connection list on 1.2.1, which adds the offset before the loop
static uint64_t link_ctrl(Cpu *c) { return c->x[19] - (rt_game_version == 143 ? 0 : CONNECTIONS); }
static void host_link8(Cpu *c) { c->x[8] = loaded_room(link_ctrl(c), (uint32_t)c->x[8]); }
static void host_link9(Cpu *c) { c->x[9] = loaded_room(link_ctrl(c), (uint32_t)c->x[9]); }
static void host_link1(Cpu *c) { c->x[1] = saved_of((uint32_t)c->x[1]); }

// Before a loop's `cmp index, #15`: over the gap, and past the last room to the 15 that ends the loop. 1.2.1 has the
// index in x8 and another register.
static uint64_t loop_index(uint64_t v) {
    uint32_t i = (uint32_t)v;
    return i == HOUSE_BASE ? FAR_FIRST : i == SLOT_END ? HOUSE_BASE : i;
}
#define NEXT(r) static void host_next##r(Cpu *c) { c->x[r] = loop_index(c->x[r]); }
NEXT(20) NEXT(21) NEXT(22) NEXT(23) NEXT(24)
#define NEXT8(r) static void host_next8_##r(Cpu *c) { c->x[8] = c->x[r] = loop_index(c->x[8]); }
NEXT8(20) NEXT8(21) NEXT8(22) NEXT8(24)

// The same for loops that count in bytes (`cmp offset, #15 * 0xa8`), some with the index beside it
static void loop_offset(uint64_t *offset, uint64_t *index) {
    if (*offset == HOUSE_BASE * STRIDE) {
        *offset = FAR_FIRST * STRIDE;
        if (index) *index = FAR_FIRST;
    } else if (*offset == SLOT_END * STRIDE) *offset = HOUSE_BASE * STRIDE;
}
static void host_off22(Cpu *c) { loop_offset(&c->x[22], 0); }
static void host_off26(Cpu *c) { loop_offset(&c->x[26], 0); }
static void host_off28(Cpu *c) { loop_offset(&c->x[28], 0); }
static void host_off23_21(Cpu *c) { loop_offset(&c->x[23], &c->x[21]); }
static void host_off25_20(Cpu *c) { loop_offset(&c->x[25], &c->x[20]); }
static void host_off26_20(Cpu *c) { loop_offset(&c->x[26], &c->x[20]); }

static void host_pointer22(Cpu *c) {   // the index in x21, a pointer into the room in x22
    if ((uint32_t)c->x[21] == HOUSE_BASE) c->x[22] += GAP * STRIDE;
    c->x[21] = loop_index(c->x[21]);
}

// Load and save count rooms as the save does (x21, already on the next one); the pointer goes over the gap
#define STEP(r) static void host_step##r(Cpu *c) { if (c->x[21] == HOUSE_BASE) c->x[r] += GAP * STRIDE; }
STEP(23) STEP(24) STEP(25)

// ---- The calls: the generated C names a host function by its guest address (recomp/patches.py @call), so each has a
// name for both versions' patch pages (1.2.1 main+0x472b000, 1.4.3 main+0x3adf000).
#define HOSTS(X)                                                                                                       \
    X(400, init) X(410, add) X(420, count) X(430, count_type) X(440, ready) X(450, picture) X(460, area) X(470, clear) \
    X(480, unplace) X(490, renumber) X(4a0, all_ready) X(4b0, any_placed) X(4c0, pair) X(4d0, match) X(4e0, find20)    \
    X(4f0, find19) X(500, count_inline) X(510, link8) X(520, link9) X(530, link1) X(540, next20) X(550, next21)        \
    X(560, next22) X(570, next23) X(580, next24) X(590, next8_20) X(5a0, next8_21) X(5b0, next8_22) X(5c0, next8_24)   \
    X(5d0, off22) X(5e0, off23_21) X(5f0, off25_20) X(600, off26_20) X(610, pointer22) X(620, step23) X(630, step24)   \
    X(640, step25) X(650, off26) X(660, off28)
#define X(at, fn) void f_700472b##at(Cpu *c) { host_##fn(c); } void f_7003adf##at(Cpu *c) { host_##fn(c); }
HOSTS(X)
#undef X

__attribute__((constructor)) static void dream_home_register(void) {
    if (rt_game_version != 121 && rt_game_version != 143) return;
    int late = rt_game_version == 143;
    game.link_valid = MOD_MAIN_BASE + (late ? 0x1b2f20 : 0x9ee828);
    game.in_area = MOD_MAIN_BASE + (late ? 0x1b438bc : 0x15a29d4);
    game.remove = MOD_MAIN_BASE + (late ? 0x1b41fb8 : 0x159fdb8);
#define X(at, fn) rt_register_host(RT_PATCH_PAGE + 0x##at, late ? f_7003adf##at : f_700472b##at);
    HOSTS(X)
#undef X
}

// ---- The save layout, before the game starts

static int schema_patch(uint8_t **raw, size_t *n, void *ctx) {
    (void)ctx;
    uint8_t *grown;
    size_t grown_n;
    const char *why;
    if (!house_schema_expand(*raw, *n, &grown, &grown_n, &why)) {
        rt_log("dream home: cannot grow the save layout (%s)", why);
        return 0;
    }
    free(*raw);
    *raw = grown, *n = grown_n;
    return 1;
}

int dream_home_schema_build(const void *in, size_t n, const void *zsdic, size_t zsdic_n, void **out, size_t *out_n) {
    *out = NULL;
    if (!rt_patch_enabled(rt_patch_set("dream_home"))) return 0;
    if (!in) return 1;
    return zs_rewrite("dream home: save layout", in, n, zsdic, zsdic_n, out, out_n, schema_patch, NULL);
}

void dream_home_schema_served(int served) {
    int set = rt_patch_set("dream_home");
    if (set < 0 || !cfg_bool("TOTK_DREAM_HOME") || (served && rt_patch_enabled(set))) return;
    rt_patch_switch(set, 0);   // off already when a mod patches its sites (mods_exefs.c mods_exefs_apply)
    refused = 1;
    rt_log("dream home: off for this start, the house keeps the game's %d rooms", HOUSE_BASE);
}

int dream_home_refused(void) { return refused; }

static int flow_patch(uint8_t *raw, size_t size, void *ctx) {
    (void)ctx;
    int changed = house_flow_patch(raw, size);
    if (changed > 0) rt_log("dream home: the shop gives out up to %d rooms (%d checks)", HOUSE_BUILD, changed);
    else rt_log("dream home: %s; the shop keeps the limit it has", changed ? "the shop's event cannot be read"
                                                                          : "no check for 15 rooms in the shop's event");
    return changed > 0;
}

int dream_home_flow_build(const void *in, size_t n, const void *zsdic, size_t zsdic_n, void **out, size_t *out_n) {
    *out = NULL;
    if (!rt_patch_enabled(rt_patch_set("dream_home"))) return 0;
    if (!in) return 1;
    return pack_zs_rewrite("dream home: the shop's event", in, n, zsdic, zsdic_n, out, out_n, flow_patch, NULL);
}

#else

int dream_home_schema_build(const void *in, size_t n, const void *zsdic, size_t zsdic_n, void **out, size_t *out_n) {
    (void)in, (void)n, (void)zsdic, (void)zsdic_n, (void)out_n;
    *out = NULL;
    return 0;
}
int dream_home_flow_build(const void *in, size_t n, const void *zsdic, size_t zsdic_n, void **out, size_t *out_n) {
    (void)in, (void)n, (void)zsdic, (void)zsdic_n, (void)out_n;
    *out = NULL;
    return 0;
}
void dream_home_schema_served(int served) { (void)served; }
int dream_home_refused(void) { return 0; }

#endif
