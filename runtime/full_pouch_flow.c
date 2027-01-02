// Adds the swap screen to the event in which Link picks a thing up (Event/EventFlow/DmF_SY_Get.bfevfl).
//
// The game's event asks whether the thing fits in its pouch. When it does not, it shows its card with "you can't carry
// any more", marks it as left behind and ends. A treasure chest goes on from that card: it opens the screen in which the
// player lets a weapon, bow or shield go, asks again, and gives him the thing when there is room now. The events added here
// are the chest's (DmF_SY_Treasurebox), in front of the one that leaves the thing behind:
//
//   the card for a full pouch -> a weapon, bow or shield? no -> [left behind, as in the game]
//                                yes -> the message and the swap screen, as the chest has them -> does it fit now?
//                                       yes -> [put in the pouch, as in the game]
//                                       no  -> close the card, left behind
//
// The file. All positions are from its start, and a table at its end (RELT) lists the 8-byte ones, as the game turns them
// into addresses: entries of a position and a mask for the 32 values from there on. New parts go in front of that table,
// so nothing of the old file moves. The list of events moves there as a whole, as do the lists of names that grow.
// Layouts: event_flow.h; an event's first value is its name, +0xa the event that follows or the number of cases, +0x18 its
// cases: 8 bytes each, the value and the event.
#include "full_pouch_flow.h"

#include <stdlib.h>
#include <string.h>

#include "event_flow.h"

enum { EVENT = 0x28, ACTOR = 0x38, MAX_OLD = 64, MAX_PTRS = 1024, NONE = 0xffff };
enum { DO = 0, IF = 1, FORK = 2, JOIN = 3, SUB = 4 };

typedef struct {
    uint8_t *p;
    size_t n, room;
    uint32_t at[MAX_PTRS];   // the new 8-byte positions
    int count, failed;
} Out;

static size_t grow(Out *o, size_t size) {   // zeroed, on a multiple of 8
    size_t at = (o->n + 7) & ~(size_t)7;
    if (o->failed || at + size > o->room) return o->failed = 1, 0;
    o->n = at + size;
    return at;
}

static void put16(Out *o, size_t at, uint16_t v) { if (!o->failed) memcpy(o->p + at, &v, 2); }
static void put32(Out *o, size_t at, uint32_t v) { if (!o->failed) memcpy(o->p + at, &v, 4); }
static uint64_t get64(const Out *o, size_t at) {
    uint64_t v = 0;
    if (!o->failed) memcpy(&v, o->p + at, 8);
    return v;
}

static void point(Out *o, size_t at, uint64_t to) {
    if (!o->failed) memcpy(o->p + at, &to, 8);
}

static void new_point(Out *o, size_t at, uint64_t to) {
    point(o, at, to);
    if (!to) return;
    if (o->count == MAX_PTRS) o->failed = 1;
    else o->at[o->count++] = (uint32_t)at;
}

static size_t text(Out *o, const char *s) {
    size_t n = strlen(s), at = grow(o, 2 + n + 1);
    put16(o, at, (uint16_t)n);
    if (!o->failed) memcpy(o->p + at + 2, s, n);
    return at;
}

// A list of an actor's names (its actions at +0x18, its queries at +0x20) with more: the number of the first new one.
static uint16_t more_names(Out *o, size_t actor, int queries, const char *const *names, int extra) {
    size_t list = actor + (queries ? 0x20 : 0x18), number = actor + (queries ? 0x32 : 0x30);
    uint16_t had = 0;
    if (!o->failed) memcpy(&had, o->p + number, 2);
    uint64_t old = get64(o, list);
    size_t at = grow(o, 8 * (size_t)(had + extra));
    for (int i = 0; i < had; i++) new_point(o, at + 8 * (size_t)i, get64(o, (size_t)old + 8 * (size_t)i));
    for (int i = 0; i < extra; i++) new_point(o, at + 8 * (size_t)(had + i), text(o, names[i]));
    point(o, list, at);   // in the game's table already
    put16(o, number, (uint16_t)(had + extra));
    return had;
}

// The names of the file's events this stands on: what one does, and the event after it.
typedef struct { uint8_t type; uint16_t next; const char *actor, *what; } Known;
static int is(const EventFlow *f, uint64_t actors, uint64_t e, const Known *k) {
    uint8_t type;
    uint16_t next, actor, nth;
    uint64_t name, list;
    if (!flow_rd(f, e + 8, &type, 1) || type != k->type || !flow_rd16(f, e + 0xa, &next) || next != k->next) return 0;
    if (type == SUB) return flow_rd64(f, e + 0x20, &name) && flow_is_name(f, name, k->what);
    return flow_rd16(f, e + 0xc, &actor) && flow_rd16(f, e + 0xe, &nth) && actor < 3 &&
           flow_rd64(f, actors + ACTOR * (uint64_t)actor, &name) && flow_is_name(f, name, k->actor) &&
           flow_rd64(f, actors + ACTOR * (uint64_t)actor + (type == IF ? 0x20 : 0x18), &list) &&
           flow_rd64(f, list + 8 * (uint64_t)nth, &name) && flow_is_name(f, name, k->what);
}

#define THING "PouchContentGuestPerformer"
#define GAME "GameSystemActor"
#define CAMERA "EventCamera"
enum { E_CAMERA = 3, E_OFF = 8, E_FITS = 9, E_TAKE = 10, E_CARD = 12, E_CLOSING = 15, E_AFTER = 16, E_LEAVE = 18, EVENTS = 20 };

static const Known known[EVENTS] = {
    [E_CAMERA] = {DO, 6, CAMERA, "EventChangeTemporarilyToPlayerCamera"},
    [E_OFF] = {DO, 13, THING, "EventTriggerAttentionOffClientAll"},
    [E_FITS] = {IF, 2, THING, "EventQueryCanAddToPorchSelf"},
    [E_TAKE] = {DO, E_CLOSING, THING, "EventTriggerAddOwnToPouch"},
    [E_CARD] = {SUB, E_LEAVE, NULL, "OpenGetWindow"},
    [E_CLOSING] = {SUB, E_AFTER, NULL, "WaitCloseGetWindow"},
    [E_AFTER] = {SUB, 17, NULL, "PostGetWindow"},
    [E_LEAVE] = {DO, E_CLOSING, THING, "EventTriggerReserveNotPushToPouchProcess"},
};

// A yes or no handed to an action: its value, as the game's own files have it
static size_t yes_no(Out *o, int yes) {
    size_t at = grow(o, 0x18);
    if (o->failed) return 0;
    o->p[at] = 3;
    put16(o, at + 2, 1);
    put32(o, at + 0x10, yes ? 0x80000001u : 0);
    return at;
}

// Named values for an action: values in the order of the names list, which is one of the file's or made here
static size_t values(Out *o, uint64_t names, int count, const size_t *value) {
    size_t at = grow(o, 0x10 + 8 * (size_t)count);
    if (o->failed) return 0;
    o->p[at] = 1;
    put16(o, at + 2, (uint16_t)count);
    new_point(o, at + 8, names);
    for (int i = 0; i < count; i++) new_point(o, at + 0x10 + 8 * (size_t)i, value[i]);
    return at;
}

// The names list (DIC) of a single value. An entry has a bit of the name to look at and the entries to go on with: the
// root goes to the one entry, and that one to itself when its lowest bit that is set is.
static size_t one_name(Out *o, const char *name, uint64_t empty) {
    size_t at = grow(o, 8 + 2 * 16);
    uint32_t bit = 0;
    for (uint8_t last = (uint8_t)name[strlen(name) - 1]; !(last >> bit & 1);) bit++;
    if (!o->failed) memcpy(o->p + at, "DIC ", 4);
    put32(o, at + 4, 1);
    put32(o, at + 8, ~0u), put16(o, at + 12, 1), put16(o, at + 14, 0), new_point(o, at + 16, empty);
    put32(o, at + 24, bit), put16(o, at + 28, 0), put16(o, at + 30, 1), new_point(o, at + 32, text(o, name));
    return at;
}

static size_t cases(Out *o, int count, const uint16_t *to) {   // for the values 0, 1, 2...
    size_t at = grow(o, 8 * (size_t)count);
    for (int i = 0; i < count; i++) put32(o, at + 8 * (size_t)i, (uint32_t)i), put16(o, at + 8 * (size_t)i + 4, to[i]);
    return at;
}

static int check(const EventFlow *f, uint64_t *fc, const char **why) {
    uint16_t flows, nactors, nevents;
    uint64_t table, actors, events;
    uint8_t magic[4];
    *why = "it is not an event flow file the port can read";
    if (f->n < 0x48 || f->n > 1u << 20 || memcmp(f->p, "BFEVFL\0\0", 8) || !flow_rd16(f, 0x20, &flows) || flows != 1 ||
        !flow_rd64(f, 0x28, &table) || !flow_rd64(f, table, fc) || !flow_rd(f, *fc, magic, 4) || memcmp(magic, "EVFL", 4) ||
        !flow_rd16(f, *fc + 0x10, &nactors) || !flow_rd16(f, *fc + 0x16, &nevents) || !flow_rd64(f, *fc + 0x28, &actors) ||
        !flow_rd64(f, *fc + 0x30, &events))
        return 0;
    *why = "its events are not the game's";
    if (nactors != 3 || nevents != EVENTS || events > f->n || f->n - events < EVENTS * EVENT || actors > f->n ||
        f->n - actors < 3 * ACTOR)
        return 0;
    for (int i = 0; i < EVENTS; i++) {
        const uint8_t type = f->p[events + EVENT * (size_t)i + 8];
        if (type != DO && type != IF && type != SUB) return 0;
        if (known[i].what && !is(f, actors, events + EVENT * (uint64_t)i, &known[i])) return 0;
    }
    for (int a = 0; a < 3; a++) {   // the lists that are copied lie in the file
        uint64_t at = actors + ACTOR * (uint64_t)a, list;
        uint16_t count;
        for (int k = 0; k < 2; k++)
            if (!flow_rd64(f, at + 0x18 + 8 * (uint64_t)k, &list) || !flow_rd16(f, at + 0x30 + 2 * (uint64_t)k, &count) ||
                count > 64 || (count && (list > f->n || f->n - list < 8 * (uint64_t)count)))
                return 0;
    }
    return 1;
}

int full_pouch_flow(uint8_t **p, size_t *n, const char **why) {
    const EventFlow f = {*p, *n};
    uint64_t fc, actors, events, camera, names, empty;
    uint32_t relt, sections, had;
    if (!check(&f, &fc, why)) return 0;
    *why = "its table of positions is not as the port knows it";
    if (!flow_rd(&f, 0x18, &relt, 4) || relt > f.n || f.n - relt < 0x28 || memcmp(f.p + relt, "RELT", 4)) return 0;
    memcpy(&sections, f.p + relt + 8, 4);
    memcpy(&had, f.p + relt + 0x10 + 0x14, 4);
    if (sections != 1 || had > 4096 || relt + 0x28 + 8 * (size_t)had != f.n) return 0;
    *why = "the camera's values are not the game's";
    memcpy(&actors, f.p + fc + 0x28, 8), memcpy(&events, f.p + fc + 0x30, 8);
    memcpy(&camera, f.p + events + EVENT * E_CAMERA + 0x10, 8);
    uint16_t two;   // IsWaitEnd 0, EnableControle 1
    if (!flow_rd16(&f, camera + 2, &two) || two != 2 || !flow_rd64(&f, camera + 8, &names) || !flow_rd64(&f, names + 16, &empty)) return 0;

    Out o = {.n = relt, .room = f.n + 0x4000};
    if (!(o.p = calloc(1, o.room))) return *why = "out of memory", 0;
    memcpy(o.p, f.p, relt);

    const size_t thing = (size_t)actors, game = thing + ACTOR;
    static const char *const open[] = {"EventOpenTreasureFullShortcutUIByOwnActorName"}, *const kind[] = {"EventQueryCheckOwnPouchContentCategory"};
    static const char *const screen[] = {"EventOpenTreasureFullSimpleInfo", "EventCloseTreasureFullShortcutUI", "EventCloseGetUI"};
    *why = "its actors are not the game's";
    for (int i = 0; i < 3; i++) {
        static const char *const who[] = {THING, GAME, CAMERA};
        if (!flow_is_name(&f, get64(&o, thing + ACTOR * (size_t)i), who[i])) return free(o.p), 0;
    }
    uint16_t a_open = more_names(&o, thing, 0, open, 1), q_kind = more_names(&o, thing, 1, kind, 1);
    uint16_t a_screen = more_names(&o, game, 0, screen, 3), a_camera, q_fits, a_off, a_leave;
    memcpy(&a_camera, f.p + events + EVENT * E_CAMERA + 0xe, 2), memcpy(&q_fits, f.p + events + EVENT * E_FITS + 0xe, 2);
    memcpy(&a_off, f.p + events + EVENT * E_OFF + 0xe, 2), memcpy(&a_leave, f.p + events + EVENT * E_LEAVE + 0xe, 2);

    const size_t yes = yes_no(&o, 1), no = yes_no(&o, 0);
    const size_t wait = values(&o, one_name(&o, "IsWaitEnd", empty), 1, &yes), still = values(&o, names, 2, (const size_t[]){no, no});

    // Kinds of things: 0 weapon, 1 bow, 2 arrow, 3 shield, 4 armour, 5 material, 6 food, 7 Zonai device, 8 key item, and two more
    enum { N_KIND = EVENTS, N_TELL, N_STILL, N_OPEN, N_CLOSE, N_MOVES, N_FITS, N_OFF, N_CARD, N_LEAVE, N_ALL };
    const size_t by_kind = cases(&o, 11, (const uint16_t[]){N_TELL, N_TELL, E_LEAVE, N_TELL, E_LEAVE, E_LEAVE, E_LEAVE, E_LEAVE, E_LEAVE, E_LEAVE, E_LEAVE});
    const size_t by_room = cases(&o, 2, (const uint16_t[]){N_OFF, N_CARD});
    const struct { uint8_t type; uint16_t next, actor, nth; size_t values, cases; } add[] = {
        {IF, 11, 0, q_kind, 0, by_kind},
        {DO, N_STILL, 1, a_screen, wait, 0},
        {DO, N_OPEN, 2, a_camera, still, 0},
        {DO, N_CLOSE, 0, a_open, wait, 0},
        {DO, N_MOVES, 1, (uint16_t)(a_screen + 1), wait, 0},
        {DO, N_FITS, 2, a_camera, (size_t)camera, 0},
        {IF, 2, 0, q_fits, 0, by_room},
        {DO, E_TAKE, 0, a_off, 0, 0},
        {DO, N_LEAVE, 1, (uint16_t)(a_screen + 2), wait, 0},
        {DO, E_AFTER, 0, a_leave, 0, 0},
    };
    _Static_assert(sizeof add / sizeof *add == N_ALL - EVENTS, "one for each");
    size_t list = grow(&o, EVENT * N_ALL);
    for (int i = 0; i < EVENTS && !o.failed; i++) {
        size_t at = list + EVENT * (size_t)i;
        memcpy(o.p + at, f.p + events + EVENT * (size_t)i, EVENT);
        for (size_t k = 0; k < EVENT; k += 8)
            if (k != 8) new_point(&o, at + k, get64(&o, at + k));
    }
    put16(&o, list + EVENT * E_CARD + 0xa, N_KIND);
    for (int i = 0; i < N_ALL - EVENTS; i++) {
        size_t at = list + EVENT * (size_t)(EVENTS + i);
        char name[] = "SwapEvent0";
        name[9] = (char)('0' + i);
        new_point(&o, at, text(&o, name));
        if (!o.failed) o.p[at + 8] = add[i].type;
        put16(&o, at + 0xa, add[i].next), put16(&o, at + 0xc, add[i].actor), put16(&o, at + 0xe, add[i].nth);
        new_point(&o, at + 0x10, add[i].values), new_point(&o, at + 0x18, add[i].cases);
    }
    point(&o, (size_t)fc + 0x30, list);
    uint16_t actions, queries;
    memcpy(&actions, f.p + fc + 0x12, 2), memcpy(&queries, f.p + fc + 0x14, 2);
    put16(&o, (size_t)fc + 0x12, (uint16_t)(actions + 4)), put16(&o, (size_t)fc + 0x14, (uint16_t)(queries + 1));
    put16(&o, (size_t)fc + 0x16, N_ALL);

    // The table: the old one's entries, then one for each new position
    size_t end = grow(&o, 0x28 + 8 * (size_t)(had + (uint32_t)o.count));
    if (o.failed) return free(o.p), *why = "the port's own part does not fit", 0;
    memcpy(o.p + end, f.p + relt, 0x28 + 8 * (size_t)had);
    put32(&o, end + 4, (uint32_t)end);
    put32(&o, end + 0x1c, (uint32_t)end), put32(&o, end + 0x24, had + (uint32_t)o.count);   // the section: all in front of the table
    for (int i = 0; i < o.count; i++) put32(&o, end + 0x28 + 8 * (had + (size_t)i), o.at[i]), put32(&o, end + 0x2c + 8 * (had + (size_t)i), 1);
    put32(&o, 0x18, (uint32_t)end), put32(&o, 0x1c, (uint32_t)o.n);
    free(*p);
    *p = o.p, *n = o.n;
    return 1;
}
