// Perfect guard window (TOTK_PARRY_WINDOW, per cent): how long a parry wards off an attack.
//
// While Link swings his shield or weapon, his animation carries an event, "just guard"; an attack that lands on it is
// parried. Two places of the game ask for the event: the function that gathers Link's state for the frame, and the
// question of his behaviour tree. The set `parry_window` turns both reads into calls here (page+0x880 and +0x890), which
// say yes for longer: from the event's start until the setting's multiple of its own length has passed in the world's
// time, which is the same at every frame rate. The longer part ends as soon as Link no longer guards.
//
// The event in the animation also says which way the shield covers, and the game notes that with a flag of its own, without
// which an attack goes through even while a parry counts. The swing has no other event that sets it, so the longer part
// does; the direction noted last is still there.
#include "parry_window.h"

#include "cfg.h"
#include "frame_rate.h"
#include "host.h"
#include "layout.h"
#include "platform/platform.h"
#include "tap_sprint.h"

#if __has_include("patches.h")
#include "patches.h"
#endif

enum { EVENT_US = 150000 };   // the event's length in the game, measured on 1.2.1

int parry_window_step(ParryWindow *w, int64_t now, double times, int event, int guards) {
    if (now < w->start) *w = (ParryWindow){0};   // another world
    if (event) {
        if (!w->on) w->start = now, w->on = w->runs = 1;
        return 1;
    }
    w->on = 0;
    if (!guards || (double)(now - w->start) >= EVENT_US * times) w->runs = 0;
    return w->runs;
}

#ifdef RT_PATCH_PAGE

enum { ACTOR = 0x18, PARTS = 0x228, PLAYER = 0x3a8 };   // a component's actor; an actor's components, the player's among them
enum { EVENTS = 0x44, JUST_GUARD = 24 };                // in an animation layer: the word of its events with the one for a parry
enum { PARRIES = 0x78, GUARDS = 0x41, GUARDS_WALKING = 0x42 };   // what Link's body does (link_verbs)
enum { FLAGS = 0x4600, COVERED = 0x8000 };              // in the player component: this frame's flags; the shield's direction is known

static int guards(void) {
    uint32_t verb[2];
    return link_verbs(verb) && (verb[0] == PARRIES || verb[0] == GUARDS || verb[0] == GUARDS_WALKING);
}

// Of this layer: is it one of Link's whose event ran last, and does a parry still count?
static PlatMutex lock = PLAT_MUTEX_INIT;
static uint64_t link_layer;   // the layer with the last event

static int counts(uint64_t layer, int event, int own) {
    static ParryWindow w;
    double times = cfg_double("TOTK_PARRY_WINDOW") / 100;
    if (!(times > 1)) return event;
    plat_mutex_lock(&lock);
    if (event && own && layer != link_layer) link_layer = layer, w = (ParryWindow){0};
    int64_t now = frame_step_world_us();
    if (layer == link_layer && now >= 0 && (own || event || w.runs)) {
        event = parry_window_step(&w, now, times, event, event || guards());
    }
    plat_mutex_unlock(&lock);
    return event;
}

// ldrb w8, [x20, #0x47] in the function that gathers a player's state; x19 is his component. Co-op friends are not him.
static void host_state(Cpu *c) {
    uint64_t layer = c->x[20];
    uint32_t b = *(uint8_t *)(layer + EVENTS + 3);
    if (*(uint64_t *)(c->x[19] + ACTOR) == frame_player_actor() && counts(layer, b & 1, 1) && !(b & 1)) {
        b |= 1;
        __atomic_fetch_or((uint64_t *)(c->x[19] + FLAGS), COVERED, __ATOMIC_RELAXED);
    }
    c->x[8] = b;
}

// ldr w22, [x0, #0x44] in the behaviour tree's question, which any actor may ask
static void host_question(Cpu *c) {
    uint32_t events = *(uint32_t *)(c->x[0] + EVENTS);
    if (c->x[0] == __atomic_load_n(&link_layer, __ATOMIC_RELAXED) && counts(c->x[0], events >> JUST_GUARD & 1, 0)) events |= 1u << JUST_GUARD;
    c->x[22] = events;
}

__attribute__((constructor)) static void parry_window_register(void) {
    rt_register_host(RT_PATCH_PAGE + 0x880, host_state);
    rt_register_host(RT_PATCH_PAGE + 0x890, host_question);
}

#endif
