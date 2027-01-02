// Tap to sprint (TOTK_TAP_SPRINT). The game sprints while its button is held; after a short press this goes on holding it.
//
// B does more than sprint: it lets go of a wall, folds the glider, puts the bow away. So whether a tap was one for
// sprinting is read off Link: he sprints because of it, or starts to within TRY_MS. That also finds the button where the
// game's option has jump and sprint swapped. A press longer than TAP_MS is a sprint held as ever and ends with it.
//
// It ends when the stick is let go, on another press of the button, on a button that opens or aims something (B would
// cancel it), when he climbs, glides or swims, and when he has not sprinted for LOST_MS: out of stamina, in a talk, a scene.
#include <string.h>

#include "cfg.h"
#include "cfg_live.h"
#include "frame_rate.h"
#include "host.h"
#include "input_map.h"
#include "layout.h"
#include "platform/platform.h"
#include "tap_sprint.h"

#define MS 1000000ull
enum { TAP_MS = 400, TRY_MS = 250, LOST_MS = 1200, REST_MS = 120 };   // REST: from one direction to the other through the middle
enum { STICK_OUT = 8000 };   // of 32767; the walk key's tilt is above it

#define BIT(b) (1ull << (b))
static const uint64_t sprint_buttons = BIT(B_B) | BIT(B_X);
static const uint64_t others = BIT(B_L) | BIT(B_R) | BIT(B_ZL) | BIT(B_ZR) | BIT(B_PLUS) | BIT(B_MINUS) | BIT(B_LEFT) |
                               BIT(B_UP) | BIT(B_RIGHT) | BIT(B_DOWN);

static void go(TapSprint *t, int step, uint64_t now) { t->step = step, t->since = now; }

uint64_t tap_sprint_step(TapSprint *t, uint64_t now, uint64_t buttons, const int32_t left[2], int (*link)(void)) {
    uint64_t pressed = buttons & ~t->before;
    t->before = buttons;
    int64_t x = left[0], y = left[1];
    if (x * x + y * y > (int64_t)STICK_OUT * STICK_OUT) t->pushed = now;
    if (!t->learned) t->learned = BIT(B_B);

    if (t->step == TAP_ON && pressed & t->button) {   // this press began here, so it is no tap when it ends
        go(t, TAP_NONE, now);
        return 0;
    }
    uint64_t press = pressed & sprint_buttons;
    if (t->step == TAP_NONE) {
        if (!press || press & (press - 1)) return 0;
        t->button = press, t->sprinted = 0, t->from_rest = -1;
        go(t, TAP_DOWN, now);
    }
    if (buttons & others || (t->step != TAP_DOWN && now - t->pushed > REST_MS * MS)) {
        go(t, TAP_NONE, now);
        return 0;
    }
    int does = link();
    if (does == LINK_UNKNOWN || does == LINK_ELSEWHERE) {
        go(t, TAP_NONE, now);
        return 0;
    }
    if (t->from_rest < 0) t->from_rest = does != LINK_SPRINTS;
    if (does == LINK_SPRINTS && t->from_rest) t->sprinted = now, t->learned = t->button;

    if (t->step == TAP_DOWN) {
        if (now - t->since > TAP_MS * MS) go(t, TAP_NONE, now);
        if (buttons & t->button || t->step == TAP_NONE) return 0;
        // Let go: a tap. Only the known sprint button is held on trial, or a swapped jump would be
        int out = now - t->pushed <= REST_MS * MS;
        go(t, !out || !t->from_rest ? TAP_NONE : t->sprinted ? TAP_ON : t->button == t->learned ? TAP_TRY : TAP_NONE, now);
    } else if (t->step == TAP_TRY) {
        if (t->sprinted) go(t, TAP_ON, now);
        else if (now - t->since > TRY_MS * MS) go(t, TAP_NONE, now);
    } else if (now - t->sprinted > LOST_MS * MS) {
        go(t, TAP_NONE, now);
    }
    return t->step == TAP_TRY || t->step == TAP_ON ? t->button : 0;
}

// ---- Link, by what movement.c found: his action's verb and the flags that the animation speed function tests

enum { PARTS = 0x228, INVOKER = 0x158, ACTION = 0x1f0, VERB = 0x28, VERB_INVOKED = 0x4c, STATE = 0x3a8, FLAGS = 0xad8 };
enum { DOES_INVOKER = 0x11c, DOES_DASH_UP = 0x45, DOES_CLIMB = 0x46, DOES_LADDER = 0x47, DOES_GLIDE = 0x5e, DOES_SWIM = 0x61 };

static int read_to(void *out, uint64_t at, size_t n) { return at && plat_mem_read(at, out, n); }
static uint64_t pointer(uint64_t base, uint64_t offset) {
    uint64_t p;
    return base && read_to(&p, base + offset, sizeof p) ? p : 0;
}

// What the first two animation layers, the body's and the arms', are for; 0 without a Link
int link_verbs(uint32_t verb[2]) {
    uint64_t invoker = pointer(pointer(frame_player_actor(), PARTS), INVOKER);
    for (int i = 0; i < 2; i++) {
        uint64_t action = pointer(invoker, ACTION + 8 * (uint64_t)i);
        if (!action || !read_to(&verb[i], action + VERB, 4)) return 0;
        if (verb[i] == DOES_INVOKER && !read_to(&verb[i], action + VERB_INVOKED, 4)) return 0;
    }
    return 1;
}

static int link_does(void) {
    uint64_t parts = pointer(frame_player_actor(), PARTS), state = pointer(parts, STATE);
    uint64_t action = pointer(pointer(parts, INVOKER), ACTION);
    uint32_t verb, flags;
    if (!state || !action || !read_to(&flags, state + FLAGS, 4) || !read_to(&verb, action + VERB, 4)) return LINK_UNKNOWN;
    if (verb == DOES_INVOKER && !read_to(&verb, action + VERB_INVOKED, 4)) return LINK_UNKNOWN;
    switch (verb) {
    case DOES_DASH_UP: case DOES_CLIMB: case DOES_LADDER: case DOES_GLIDE: case DOES_SWIM: return LINK_ELSEWHERE;
    case 1: case 0xc: case 0x28: case 0x3f: case 0x41: case 0x42: return flags & 1 ? LINK_SPRINTS : LINK_WALKS;   // movement.c on_foot
    }
    return flags >> 19 & 1 ? LINK_ELSEWHERE : LINK_BUSY;   // the bit: he swims
}

uint64_t tap_sprint_input(uint64_t buttons, const int32_t left[2], int play) {
    static CfgLiveBool wanted = {.name = "TOTK_TAP_SPRINT"};
    static TapSprint tap;
    if (!cfg_live_bool(&wanted) || !play) {
        tap = (TapSprint){.before = buttons, .learned = tap.learned};
        return 0;
    }
    int was = tap.step;
    uint64_t hold = tap_sprint_step(&tap, plat_now_ns(), buttons, left, link_does);
    if (tap.step != was && (was == TAP_ON || tap.step == TAP_ON)) {
        const char *log = cfg_get("TOTK_MOVEMENT_LOG");   // environment only, as movement.c
        if (log && !strcmp(log, "1")) rt_log("tap sprint: %s", tap.step == TAP_ON ? "on" : "off");
    }
    return hold;
}
