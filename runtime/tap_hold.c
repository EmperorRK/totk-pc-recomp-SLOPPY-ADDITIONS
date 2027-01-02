// Tap to guard (TOTK_TAP_GUARD) and tap to aim (TOTK_TAP_AIM). The game guards while ZL is held, and draws the bow while ZR
// is and shoots when it is let go; after a short press this goes on holding the button, until the next press lets it go.
//
// Both buttons do other things in menus, with an ability or on the map, so whether a tap was one for this is read off Link:
// he guards or has the bow in his hand as it ends, or within TRY_MS. A press longer than TAP_MS is held as ever and ends
// with it. It ends by itself when a menu is opened, when he climbs, glides or swims with the shield, and when he has not
// done it for LOST_MS: a talk, a scene, a fall. B puts the arrow away, as the game has it.
#include "tap_hold.h"

#include <string.h>

#include "cfg.h"
#include "cfg_live.h"
#include "host.h"
#include "input_map.h"
#include "platform/platform.h"
#include "tap_sprint.h"

#define MS 1000000ull
enum { TAP_MS = 400, TRY_MS = 250, LOST_MS = 1200, STALL_MS = 100 };   // a frame counts for no more than STALL_MS
#define BIT(b) (1ull << (b))

static void go(TapHold *t, int step, uint64_t now) { t->step = step, t->since = now; }

uint64_t tap_hold_step(TapHold *t, const HoldKind *k, uint64_t now, uint64_t buttons) {
    uint64_t pressed = buttons & ~t->before, button = k->button;
    if (t->last && now - t->last > STALL_MS * MS) {   // the game stood still: a tap is not a long press for that
        uint64_t lost = now - t->last - STALL_MS * MS;
        t->since += lost;
        if (t->seen) t->seen += lost;
    }
    t->last = now;
    t->before = buttons;
    if (t->step == HOLD_LET && !(buttons & button)) go(t, HOLD_NONE, now);
    if (t->step == HOLD_LET) return buttons & ~button;
    if (t->step == HOLD_NONE) {
        if (!(pressed & button)) return buttons;
        t->seen = 0;
        go(t, HOLD_DOWN, now);
    } else if (t->step != HOLD_DOWN && pressed & button) {
        go(t, HOLD_LET, now);
        return buttons & ~button;
    }
    int does = pressed & k->ends ? HOLD_NEVER : k->does();
    if (does == HOLD_NEVER) {
        go(t, HOLD_NONE, now);
        return buttons;
    }
    if (does == HOLD_DOES) t->seen = now;

    if (t->step == HOLD_DOWN) {
        if (now - t->since > TAP_MS * MS) go(t, HOLD_NONE, now);
        else if (!(buttons & button)) go(t, t->seen ? HOLD_ON : HOLD_TRY, now);
    } else if (t->step == HOLD_TRY) {
        if (t->seen) go(t, HOLD_ON, now);
        else if (now - t->since > TRY_MS * MS) go(t, HOLD_NONE, now);
    } else if (now - t->seen > LOST_MS * MS) {
        go(t, HOLD_NONE, now);
    }
    return t->step == HOLD_TRY || t->step == HOLD_ON ? buttons | button : buttons;
}

// ---- Link, by the verbs of his two first animation layers: the whole body's and the arms'

enum { BODY_DASH_UP = 0x45, BODY_CLIMBS = 0x46, BODY_LADDER = 0x47, BODY_GLIDES = 0x5e, BODY_SWIMS = 0x61 };
enum { BODY_GUARDS = 0x41, BODY_GUARDS_WALKING = 0x42, BODY_PARRIES = 0x78, ARMS_SHIELD = 0x39, ARMS_BOW = 0x3b };

static int guards(void) {   // without a shield ZL still keeps Link turned to an enemy, which the body shows
    uint32_t verb[2];
    if (!link_verbs(verb)) return HOLD_NEVER;
    switch (verb[0]) {
    case BODY_DASH_UP: case BODY_CLIMBS: case BODY_LADDER: case BODY_GLIDES: case BODY_SWIMS: return HOLD_NEVER;
    case BODY_GUARDS: case BODY_GUARDS_WALKING: case BODY_PARRIES: return HOLD_DOES;
    }
    return verb[1] == ARMS_SHIELD || verb[1] == ARMS_BOW ? HOLD_DOES : HOLD_OTHER;   // the bow: aimed while ZL is held
}

static int aims(void) {   // also in the air, off the glider and on a horse
    uint32_t verb[2];
    return !link_verbs(verb) ? HOLD_NEVER : verb[1] == ARMS_BOW ? HOLD_DOES : HOLD_OTHER;
}

uint64_t tap_hold_input(uint64_t buttons, int play) {
    static CfgLiveBool wanted[2] = {{.name = "TOTK_TAP_GUARD"}, {.name = "TOTK_TAP_AIM"}};
    static const HoldKind kinds[2] = {{BIT(B_ZL), BIT(B_PLUS) | BIT(B_MINUS), guards},
                                      {BIT(B_ZR), BIT(B_PLUS) | BIT(B_MINUS) | BIT(B_B), aims}};
    static TapHold hold[2];
    for (int i = 0; i < 2; i++) {
        if (!cfg_live_bool(&wanted[i]) || !play) {
            hold[i] = (TapHold){.before = buttons};
            continue;
        }
        int was = hold[i].step;
        uint64_t since = hold[i].since;
        buttons = tap_hold_step(&hold[i], &kinds[i], plat_now_ns(), buttons);
        int now = hold[i].step;
        if (now != was && (was == HOLD_ON || now == HOLD_ON || now == HOLD_NONE)) {
            const char *log = cfg_get("TOTK_MOVEMENT_LOG");   // environment only, as movement.c
            if (log && !strcmp(log, "1")) {
                if (now == HOLD_ON || was == HOLD_ON) rt_log("tap to %s: %s", i ? "aim" : "guard", now == HOLD_ON ? "on" : "off");
                else if (was != HOLD_LET) rt_log("tap to %s: not taken, step %d after %llu ms, %s", i ? "aim" : "guard", was,
                                                 (unsigned long long)((plat_now_ns() - since) / MS), hold[i].seen ? "seen" : "not seen");
            }
        }
    }
    return buttons;
}
