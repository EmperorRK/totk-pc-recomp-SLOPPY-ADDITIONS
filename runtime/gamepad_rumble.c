// The gamepad's vibration. The game's thread leaves its latest wish here and goes on: over Bluetooth, telling a controller
// takes tens of milliseconds. A thread of its own tells it, and of what comes in meanwhile only the latest counts.
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "gamepad_sdl.h"
#include "host.h"
#include "input.h"

typedef struct {
    enum { NOTHING, MOTORS, ACTUATORS } what;
    uint16_t low, high;
    uint32_t ms;
    uint8_t hd[8];
} Wish;
static const Wish rest = {.what = ACTUATORS, .hd = {0x00, 0x01, 0x40, 0x40, 0x00, 0x01, 0x40, 0x40}};   // both of them

static int32_t motors;        // the gamepad has them
static int32_t hd_kind;       // it takes the game's own values: 1 a Pro Controller, 2 a single Joy-Con

static PlatMutex lock = PLAT_MUTEX_INIT;   // the rest
static PlatCond news = PLAT_COND_INIT;
static Wish latest;
static PlatThread *runner;
static int ending;
static uint64_t hd_until;     // the actuators play what they were told last until told otherwise, but not longer; 0: at rest

int rumble_meet(SDL_Gamepad *g) {
    int has = g && SDL_GetBooleanProperty(SDL_GetGamepadProperties(g), SDL_PROP_GAMEPAD_CAP_RUMBLE_BOOLEAN, false), hd = 0;
    if (has && !steam_made(g)) switch (SDL_GetGamepadType(g)) {
        case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO: hd = 1; break;
        case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
        case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT: hd = 2; break;
        default: break;   // of a pair SDL would tell only one half
    }
    plat_xchg32(&motors, has);
    plat_xchg32(&hd_kind, hd);
    if (!g) {
        plat_mutex_lock(&lock);
        latest.what = NOTHING;   // it was meant for the one that is gone
        plat_mutex_unlock(&lock);
    }
    return has;
}

static void pass_on(const Wish *w) {
    // With a handle of its own the lock need not be held while the controller is told: closing it elsewhere only counts down
    plat_mutex_lock(&gamepads_lock);
    SDL_Gamepad *current = plat_cas32(&motors, 0, 0) ? gamepad_current() : NULL;
    SDL_Gamepad *g = current ? SDL_OpenGamepad(SDL_GetGamepadID(current)) : NULL;
    plat_mutex_unlock(&gamepads_lock);
    if (!g) return;
    if (w->what == MOTORS) {
        SDL_RumbleGamepad(g, w->low, w->high, w->ms);
        if (cfg_bool("TOTK_RUMBLE_TRIGGERS")) SDL_RumbleGamepadTriggers(g, w->high, w->high, w->ms);   // the motors in an Xbox pad's triggers
    } else {
        // The report a Switch sends: its number, a counter SDL fills in, four bytes for each side
        uint8_t report[10] = {0x10};
        memcpy(report + 2, w->hd, sizeof w->hd);
        if (!SDL_SendGamepadEffect(g, report, sizeof report) && plat_xchg32(&hd_kind, 0))
            rt_log("input: \"%s\" refused an HD rumble report (%s): rumble goes through SDL's two-motor rumble",
                   SDL_GetGamepadName(g), SDL_GetError());
    }
    SDL_CloseGamepad(g);
}

static void pass_all_on(void *unused) {
    (void)unused;
    for (;;) {
        plat_mutex_lock(&lock);
        while (latest.what == NOTHING && !ending) plat_cond_wait(&news, &lock);
        int last = ending;
        Wish w = latest;
        latest.what = NOTHING;
        plat_mutex_unlock(&lock);
        if (last) break;
        pass_on(&w);
    }
    // The end. SDL knows nothing of what the actuators were told and drops a stop of motors it never started.
    pass_on(&(Wish){.what = MOTORS});
    if (input_rumble_hd_ready()) pass_on(&rest);
}

// A controller goes on shaking for the time it was told, even without the game. One that does not answer is not waited for.
static void stop(void) {
    plat_mutex_lock(&lock);
    ending = 1;
    plat_cond_signal(&news);
    plat_mutex_unlock(&lock);
    plat_thread_join_ns(runner, 300000000);
}

static void leave(Wish w) {   // under the lock
    if (!runner && !ending) {
        runner = plat_thread_new(pass_all_on, NULL, "rumble");
        if (!runner) rt_fatal("input: cannot start the rumble thread");
        atexit(stop);
    }
    latest = w;
    plat_cond_signal(&news);
}

int input_rumble(uint16_t low, uint16_t high, uint32_t ms) {
    if (!plat_cas32(&motors, 0, 0)) return 0;
    plat_mutex_lock(&lock);
    leave((Wish){.what = MOTORS, .low = low, .high = high, .ms = ms});
    plat_mutex_unlock(&lock);
    return 1;
}

int input_rumble_hd_ready(void) { return plat_cas32(&hd_kind, 0, 0); }

int input_rumble_hd(const uint8_t data[8]) {
    if (!input_rumble_hd_ready()) return 0;
    Wish w = {.what = ACTUATORS};
    memcpy(w.hd, data, sizeof w.hd);
    plat_mutex_lock(&lock);
    hd_until = memcmp(data, rest.hd, sizeof rest.hd) ? plat_now_ns() + 250000000 : 0;
    leave(w);
    plat_mutex_unlock(&lock);
    return 1;
}

// A game that hangs or loads must not leave the controller humming. A wish for the motors goes first; the next tick tries
// again.
void rumble_tick(void) {
    plat_mutex_lock(&lock);
    if (hd_until && plat_now_ns() > hd_until && latest.what != MOTORS) {
        hd_until = 0;
        leave(rest);
    }
    plat_mutex_unlock(&lock);
}
