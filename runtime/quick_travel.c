// Quick fast travel: TOTK_QUICK_TRAVEL (0 or 1, read at start).
//
// A fast travel plays two events around the load. DmF_SY_WarpIn turns the player into strands before the loading
// screen opens (about 165 frames at 30 a second on foot), DmF_SY_WarpOut brings the player back while the screen fades
// away and after it (about 150 frames, the HUD returns at its end). Their length is only in the files' numbers: the
// Frames of EventWait, the MoveTime of the camera moves and the FadeFrame of EventTriggerPlayerSetModelWarpEffect.
// With the setting on, rom_made.c serves both files with those numbers divided by DIVIDE. Every event still runs, in the
// game's order: the player is stopped, unequipped, kept on a horse or in the water, and released as in the game. The
// load between them is the game's own.
//
// The arrival's strands take over two seconds to come down, so after the shortened event they would fall on a player who
// already walks. The step that starts them (EventTriggerEmitXLink with STRANDS) gets the empty effect name its sound
// name holds; the player still fades in.
//
// Values of 1 frame or less hand a step over to the next frame and are left alone. A mod's copy of a file is the base
// when one is served (rom_made.c change). The numbers change in place, so nothing moves. Both files are the same
// in 1.2.1 and 1.4.3.
#include <math.h>
#include <string.h>

#include "event_flow.h"
#include "quick_travel.h"

#ifndef QUICK_TRAVEL_NO_RUNTIME
#include "cfg.h"
#include "host.h"
#endif

#define DIVIDE 5
#define LEAST 2         // frames a shortened value keeps
#define STRANDS "DmF_SY_WarpOut_Warp"
#define MAX_SLOTS 512   // values to change in one file; the game's files have 48 at most

typedef struct {
    EventFlow file;
    size_t slot[MAX_SLOTS];   // the values found, each once: two events may share a parameter set
    uint8_t is_float[MAX_SLOTS], is_wait[MAX_SLOTS];
    int count;
    size_t effect;       // the strands' effect name (a pointer to a string), 0 when the file has none
    uint64_t no_effect;  // what it gets: the pointer of the same step's empty sound name
} Flow;

static int add_slot(Flow *f, uint64_t params, const char *key, int is_wait) {
    uint64_t at;
    uint8_t type = 0;
    if (!flow_param(&f->file, params, key, &at, &type)) return 0;
    if (!at || (type != 2 && type != 4)) return 1;   // absent, or handed in by the caller of the event: no number here
    for (int i = 0; i < f->count; i++)
        if (f->slot[i] == at) return 1;
    if (f->count == MAX_SLOTS) return 0;
    f->slot[f->count] = (size_t)at;
    f->is_float[f->count] = type == 4;
    f->is_wait[f->count++] = (uint8_t)is_wait;
    return 1;
}

// The arrival's strands: finds the pointer to their name and the empty name beside it.
static int add_effect(Flow *f, uint64_t params) {
    uint64_t effect, sound, name, none;
    uint8_t te = 0, ts = 0;
    if (!flow_param(&f->file, params, "ELinkKey", &effect, &te) || !flow_param(&f->file, params, "SLinkKey", &sound, &ts)) return 0;
    if (!effect || !sound || te != 5 || ts != 5) return 1;
    if (!flow_rd64(&f->file, effect, &name) || !flow_rd64(&f->file, sound, &none)) return 0;
    if (flow_is_name(&f->file, name, STRANDS) && flow_is_name(&f->file, none, "")) f->effect = (size_t)effect, f->no_effect = none;
    return 1;
}

// Collects the numbers of every action event of the flowchart at fc.
static int collect(Flow *f, uint64_t fc) {
    static const struct { const char *action, *key; int wait; } wanted[] = {
        {"EventWait", "Frames", 1},
        {"EventMoveToTargetPosCamera", "MoveTime", 0},
        {"EventMoveToTargetPosCameraAsToPose", "MoveTime", 0},
        {"EventTriggerPlayerSetModelWarpEffect", "FadeFrame", 0}};
    uint8_t magic[4];
    uint16_t nactors, nevents;
    uint64_t actors, events;
    if (!flow_rd(&f->file, fc, magic, 4) || memcmp(magic, "EVFL", 4) || !flow_rd16(&f->file, fc + 0x10, &nactors) ||
        !flow_rd16(&f->file, fc + 0x16, &nevents) || !flow_rd64(&f->file, fc + 0x28, &actors) || !flow_rd64(&f->file, fc + 0x30, &events))
        return 0;
    for (uint32_t i = 0; i < nevents; i++) {
        uint64_t e = events + 0x28 * (uint64_t)i, a, names, name, params;
        uint8_t type;
        uint16_t actor, action, nactions;
        if (!flow_rd(&f->file, e + 8, &type, 1)) return 0;
        if (type != 0) continue;   // a switch, fork, join or sub flow
        if (!flow_rd16(&f->file, e + 0xc, &actor) || !flow_rd16(&f->file, e + 0xe, &action) || !flow_rd64(&f->file, e + 0x10, &params) || actor >= nactors)
            return 0;
        a = actors + 0x38 * (uint64_t)actor;
        if (!flow_rd64(&f->file, a + 0x18, &names) || !flow_rd16(&f->file, a + 0x30, &nactions) || action >= nactions ||
            !flow_rd64(&f->file, names + 8 * (uint64_t)action, &name))
            return 0;
        for (size_t k = 0; k < sizeof wanted / sizeof *wanted; k++)
            if (flow_is_name(&f->file, name, wanted[k].action) && !add_slot(f, params, wanted[k].key, wanted[k].wait)) return 0;
        if (flow_is_name(&f->file, name, "EventTriggerEmitXLink") && !add_effect(f, params)) return 0;
    }
    return 1;
}

int quick_travel_patch(uint8_t *p, size_t n, unsigned *was, unsigned *now) {
    Flow f = {.file = {p, n}};
    uint16_t flows;
    uint64_t table, fc;
    *was = *now = 0;
    if (n < 0x48 || memcmp(p, "BFEVFL\0\0", 8) || !flow_rd16(&f.file, 0x20, &flows) || !flow_rd64(&f.file, 0x28, &table)) return -1;
    for (uint32_t i = 0; i < flows; i++)
        if (!flow_rd64(&f.file, table + 8 * (uint64_t)i, &fc) || !collect(&f, fc)) return -1;
    int changed = 0;
    for (int i = 0; i < f.count; i++) {
        int32_t whole = 0;
        float real = 0;
        if (f.is_float[i]) memcpy(&real, p + f.slot[i], 4);
        else memcpy(&whole, p + f.slot[i], 4), real = (float)whole;
        float less = real;
        if (real > LEAST && real < 1e6f) {   // false for a NaN too
            less = ceilf(real / DIVIDE);
            if (less < LEAST) less = LEAST;
            whole = (int32_t)less;
            if (f.is_float[i]) memcpy(p + f.slot[i], &less, 4);
            else memcpy(p + f.slot[i], &whole, 4);
            changed++;
        }
        if (f.is_wait[i] && real > 0 && real < 1e6f) *was += (unsigned)real, *now += (unsigned)less;
    }
    if (f.effect && changed) memcpy(p + f.effect, &f.no_effect, 8), changed++;
    return changed;
}

#ifndef QUICK_TRAVEL_NO_RUNTIME
static int flow_patch(uint8_t *raw, size_t size, void *ctx) {
    (void)ctx;
    unsigned was, now;
    int changed = quick_travel_patch(raw, size, &was, &now);
    if (changed <= 0) {
        rt_log("quick travel: %s; this part of a fast travel keeps the game's length",
               changed ? "the event is not a flow file the port can read" : "the event has no waits to shorten");
        return 0;
    }
    rt_log("quick travel: %d values shortened, the event's waits %u -> %u frames in all branches", changed, was, now);
    return 1;
}

int quick_travel_build(const void *in, size_t n, const void *zsdic, size_t zsdic_n, void **out, size_t *out_n) {
    *out = NULL;
    if (!cfg_bool("TOTK_QUICK_TRAVEL")) return 0;
    if (!in) return 1;   // rom_made.c asks whether the file is needed before reading it
    return pack_zs_rewrite("quick travel: a fast travel event", in, n, zsdic, zsdic_n, out, out_n, flow_patch, NULL);
}
#endif
