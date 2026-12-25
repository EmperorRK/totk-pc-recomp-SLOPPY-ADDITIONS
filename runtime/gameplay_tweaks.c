// The mouse wheel and A / D as controls of their own (gameplay_tweaks.h). Everything ends up as buttons and sticks of
// the pad, as a player would press them, so the game's own controls and limits hold:
//  - with an object in Ultrahand the wheel turns it (R + a D-pad tap a notch; C held: the other axis), and with the
//    right mouse button held it moves it further or nearer (a D-pad tap);
//  - in an open item strip or wheel it steps through the items (a tap of the right stick), and so do A and D;
//  - on the map it zooms (the right stick up or down, dying away);
//  - otherwise it picks a weapon: it opens the strip with D-pad right, steps with the right stick, and leaves it open
//    until E takes the weapon.
// Tests: tests/gameplay_tweaks_check.py.
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "gameplay_tweaks.h"
#include "host.h"
#include "input.h"
#include "input_map.h"
#include "input_wsys.h"
#include "platform/platform.h"

#define ON(b) (1ull << (b))
#define DPAD (ON(B_LEFT) | ON(B_UP) | ON(B_RIGHT) | ON(B_DOWN))
#define MENUS (ON(B_PLUS) | ON(B_MINUS))
#define SHOULDERS (ON(B_L) | ON(B_R) | ON(B_ZL) | ON(B_ZR))
enum { STICK = 32767, STEPS_MAX = 16 };

static PlatMutex lock = PLAT_MUTEX_INIT;   // for everything below: the window's thread turns the wheel, the game's polls

// ---- the page's settings
static struct {
    unsigned version;
    int read;
    int on, rotate, c_axis, distance, items, items_ad, map, weapons;
    double rotate_speed, distance_speed, items_speed, map_speed, weapons_speed;
} set;

typedef enum { NOTHING, TURN, MOVE, ITEM, ZOOM, WEAPON } Job;

// Turns of the wheel, collected into whole steps
typedef struct { double part; int way, waiting; } Steps;

// Steps as taps: three frames down, one up
static struct { Job job; int c_axis; Steps steps; int beat, r_down, tapped; uint64_t frame; int down; } tap;
static double zoom;   // the stick's push on the map

typedef enum { CLOSED, OPENING, STEP, REST, OPEN } Strip;
static struct {
    Strip state;
    Steps steps;
    int turned;        // the way the wheel turned last
    int take;          // E: close it once the steps are done
    int polls;         // frames in this state
    uint64_t since;    // when it began, ns
    uint64_t frame;
} strip;

static struct { int a, d; } held;                    // instead of the pad's own
static struct { int c, right, e, e_was; } taken;     // keys kept from the game until they are let go
static uint64_t pad;                                 // the buttons at the last poll

static void stop_all(void) {
    memset(&tap, 0, sizeof tap);
    memset(&strip, 0, sizeof strip);
    zoom = 0;
}

static void read_settings(void) {
    static const struct { const char *key; int *to; } switches[] = {
        {"TOTK_GAMEPLAY_TWEAKS_ENABLED", &set.on},          {"TOTK_GAMEPLAY_ULTRAHAND_ROTATE", &set.rotate},
        {"TOTK_GAMEPLAY_ULTRAHAND_C_AXIS", &set.c_axis},    {"TOTK_GAMEPLAY_ULTRAHAND_DISTANCE", &set.distance},
        {"TOTK_GAMEPLAY_ITEM_WHEEL", &set.items},           {"TOTK_GAMEPLAY_ITEM_AD", &set.items_ad},
        {"TOTK_GAMEPLAY_MAP_ZOOM", &set.map},               {"TOTK_GAMEPLAY_WEAPON_WHEEL", &set.weapons},
    };
    static const struct { const char *key; double *to; } speeds[] = {
        {"TOTK_GAMEPLAY_ROTATION_SENSITIVITY", &set.rotate_speed}, {"TOTK_GAMEPLAY_DISTANCE_SENSITIVITY", &set.distance_speed},
        {"TOTK_GAMEPLAY_ITEM_SENSITIVITY", &set.items_speed},      {"TOTK_GAMEPLAY_MAP_ZOOM_SENSITIVITY", &set.map_speed},
        {"TOTK_GAMEPLAY_WEAPON_SENSITIVITY", &set.weapons_speed},
    };
    unsigned version = cfg_version();
    if (set.read && set.version == version) return;
    set.read = 1, set.version = version;
    for (size_t i = 0; i < sizeof switches / sizeof *switches; i++) *switches[i].to = cfg_bool(switches[i].key);
    for (size_t i = 0; i < sizeof speeds / sizeof *speeds; i++) {
        double v = cfg_double(speeds[i].key);
        *speeds[i].to = v >= 0.25 && v <= 4 ? v : 1;
    }
    stop_all();
}

static void enter(void) {
    plat_mutex_lock(&lock);
    read_settings();
}

static int leave(int answer) {
    plat_mutex_unlock(&lock);
    return answer;
}

// ---- what the wheel is for right now
static int holds_object(uint64_t b) {
    return input_camera_context() == INPUT_CAM_ULTRAHAND_OBJECT && !(b & (ON(B_L) | DPAD | ON(B_B) | MENUS));
}

static int in_items(uint64_t b) {
    return !(b & ON(B_L)) && (b & DPAD || input_camera_context() == INPUT_CAM_MENU_WHEEL);
}

static int on_map(uint64_t b) {
    if (!set.map || b & SHOULDERS || holds_object(b) || in_items(b)) return 0;
    switch (input_camera_context()) {
    case INPUT_CAM_AIM: case INPUT_CAM_SCOPE: case INPUT_CAM_ULTRAHAND_OBJECT: case INPUT_CAM_LOCK_ON: return 0;
    // Only the map that menu_cursor.c sees (1.4.3 with the setting on): a guess would tilt the camera in the field
    default: return menu_cursor_map();
    }
}

// Whether the weapon strip may open, or stay open
static int weapons_ok(uint64_t b, int right_down) {
    if (!set.on || !set.weapons || right_down || b & (SHOULDERS | DPAD | MENUS)) return 0;
    if (!ikb_captured() || menu_cursor_map() || menu_cursor_pointer()) return 0;
    switch (input_camera_context()) {
    case INPUT_CAM_FREE_ROAM: case INPUT_CAM_LOCK_ON: case INPUT_CAM_VEHICLE: break;
    // The open strip itself reads so. But a menu does too, and there D-pad right and the stick would move its cursor
    case INPUT_CAM_UNCLASSIFIED: case INPUT_CAM_MENU_WHEEL: return strip.state != CLOSED;
    default: return 0;
    }
    return strip.state != CLOSED ||
           !(menu_cursor_shortcut() == 1 || menu_cursor_strip() || menu_cursor_camera() || menu_cursor_menu());
}

static Job job_now(int right_down) {
    if (holds_object(pad)) return right_down && set.distance ? MOVE : set.rotate ? TURN : NOTHING;
    if (pad & DPAD && set.items && in_items(pad)) return ITEM;
    return on_map(pad) ? ZOOM : weapons_ok(pad, right_down) ? WEAPON : NOTHING;
}

// ---- the wheel
// Adds a turn; 1 when it makes at least one step
static int turn(Steps *s, double notches) {
    s->part += notches;
    int whole = (int)s->part;
    if (!whole) return 0;
    s->part -= whole;
    s->way = whole > 0 ? 1 : -1;
    s->waiting += abs(whole);
    if (s->waiting > STEPS_MAX) s->waiting = STEPS_MAX;
    return 1;
}

static void strip_go(Strip state, uint64_t now) {
    strip.state = state;
    strip.since = now;
    strip.polls = 0;
}

static void weapon_turn(double notches) {
    uint64_t now = plat_now_ns();
    int way = notches > 0 ? 1 : -1;
    if (strip.turned == -way) {   // back again: what is still to come is no longer wanted
        strip.steps.part = strip.steps.waiting = 0;
        if (strip.state == STEP) strip_go(REST, now);
    }
    strip.turned = way;
    if (!turn(&strip.steps, notches * set.weapons_speed)) return;
    strip.take = 0;
    if (strip.state == CLOSED) {
        strip_go(OPENING, now);
    } else if (strip.state == OPEN) {
        strip.steps.waiting--;
        strip_go(STEP, now);
    }
}

void gameplay_tweaks_wheel(double delta, int c_down, int right_down) {
    if (!isfinite(delta) || delta == 0) return;
    delta = fmax(-STEPS_MAX, fmin(STEPS_MAX, delta));
    enter();
    Job job = set.on ? job_now(right_down) : NOTHING;
    if (job == NOTHING) {
        stop_all();
    } else if (job == WEAPON) {
        weapon_turn(delta);
    } else {
        if (strip.state != CLOSED) memset(&strip, 0, sizeof strip);
        if (job == ZOOM) {
            zoom = fmax(-65536, fmin(65536, zoom - delta * set.map_speed * 16000));
        } else {
            int c_axis = job == TURN && set.c_axis && c_down;
            if (tap.job != job || tap.c_axis != c_axis || delta * tap.steps.way < 0) stop_all();
            tap.job = job;
            tap.c_axis = c_axis;
            int idle = !tap.steps.waiting && !tap.beat;
            double speed = job == TURN ? set.rotate_speed : job == MOVE ? set.distance_speed : set.items_speed;
            if (turn(&tap.steps, delta * speed) && idle) tap.tapped = 0;   // begin within this frame
        }
    }
    leave(0);
}

// ---- the pad
// The tap for this frame: every poll of a frame gets the same
static void tap_frame(uint64_t frame) {
    if (tap.tapped && tap.frame == frame) return;
    tap.tapped = 1;
    tap.frame = frame;
    tap.down = 0;
    int busy = tap.steps.waiting || tap.beat, had_r = tap.r_down;
    tap.r_down = busy && tap.job == TURN;
    if (!busy || had_r < tap.r_down) return;   // R goes down a frame before the first tap
    if (!tap.beat) tap.steps.waiting--, tap.beat = 4;
    tap.down = --tap.beat > 0;
}

static void tap_apply(uint64_t frame, int right_down, uint64_t *b, int32_t *rx, int32_t *ry) {
    int object = holds_object(*b), items = in_items(*b);
    if ((tap.job == TURN && !(object && set.rotate && !(right_down && set.distance))) ||
        (tap.job == MOVE && !(object && set.distance && right_down)) || (tap.job == ITEM && !(items && set.items)))
        stop_all();
    tap_frame(frame);
    if (!on_map(*b)) {
        zoom = 0;
    } else if (fabs(zoom) > 50) {
        int32_t push = (int32_t)fmax(-STICK, fmin(STICK, zoom));
        if (abs(push) > abs(*ry)) *ry = push;
        zoom *= 0.78;
        if (fabs(zoom) < 100) zoom = 0;
    }
    int forward = tap.steps.way > 0;
    switch (tap.job) {
    case TURN:
        if (tap.r_down) *b |= ON(B_R), *rx = *ry = 0;   // the game turns the object with the right stick too
        if (tap.down) *b |= tap.c_axis ? ON(forward ? B_DOWN : B_UP) : ON(forward ? B_RIGHT : B_LEFT);
        return;
    case MOVE:
        if (tap.down) *b |= ON(forward ? B_DOWN : B_UP);
        return;
    case ITEM:
        if (!tap.down && !tap.beat && !tap.steps.waiting) break;
        *rx = tap.down ? STICK * tap.steps.way : 0;
        *ry = 0;
        return;
    default: break;
    }
    if (items && set.items_ad && (held.a || held.d)) *rx = STICK * (!!held.d - !!held.a), *ry = 0;
}

// The strip's next state, once this one has lasted
static void strip_frame(uint64_t frame) {
    uint64_t now = plat_now_ns(), ms = (now - strip.since) / 1000000;
    int done = 0;
    if (strip.frame != frame) strip.frame = frame, strip.polls++;
    switch (strip.state) {
    case OPENING:   // until the game shows it, or it must have
        done = (ms >= 75 && strip.polls >= 3 && menu_cursor_shortcut() == 1) || (ms >= 135 && strip.polls >= 4);
        break;
    case STEP:
        if (ms >= 42 && strip.polls >= 2) strip_go(REST, now);
        return;
    case REST: done = ms >= 36 && strip.polls >= 2; break;
    default: done = strip.take; break;
    }
    if (!done) return;
    if (strip.steps.waiting && strip.state != OPEN) strip.steps.waiting--, strip_go(STEP, now);
    else if (strip.take) memset(&strip, 0, sizeof strip);
    else strip_go(OPEN, now);
}

void gameplay_tweaks_apply(uint64_t frame, int active, uint64_t *buttons, int32_t *lx, int32_t *ly, int32_t *rx, int32_t *ry) {
    (void)lx, (void)ly;
    enter();
    pad = *buttons;
    if (!active || !set.on) {
        stop_all();
        held.a = held.d = 0;
        leave(0);
        return;
    }
    int right_down = ikb_down(KEY_MOUSE_R);
    if (strip.state != CLOSED && (pad & ON(B_B) || !weapons_ok(pad, right_down))) memset(&strip, 0, sizeof strip);
    if (strip.state != CLOSED) strip_frame(frame);
    if (strip.state != CLOSED) {
        *buttons |= ON(B_RIGHT);
        *rx = strip.state == STEP ? STICK * strip.steps.way : 0;
        *ry = 0;
    } else {
        tap_apply(frame, right_down, buttons, rx, ry);
    }
    leave(0);
}

// ---- the keys
// Whether a key is ours now: from the moment it is used here until it is let go
static int keep(int *is_taken, uint8_t *key, int used) {
    *is_taken = *key && (*is_taken || used);
    if (*is_taken) *key = 0;
    return *is_taken;
}

void gameplay_tweaks_prepare_keys(uint8_t *down, uint64_t pad_buttons) {
    enter();
    int e = down[KEY_E], c = down[KEY_C], right = down[KEY_MOUSE_R], e_now = e && !taken.e_was;
    held.a = held.d = 0;
    taken.e_was = e;
    if (!set.on) {
        taken.c = taken.right = taken.e = 0;
        leave(0);
        return;
    }
    int object = input_camera_context() == INPUT_CAM_ULTRAHAND_OBJECT;
    if (object && tap.job == TURN && tap.c_axis != (set.c_axis && c)) stop_all();
    keep(&taken.c, &down[KEY_C], object && set.rotate && set.c_axis && !(set.distance && right));
    keep(&taken.right, &down[KEY_MOUSE_R], object && set.distance);
    int takes = strip.state != CLOSED && e_now;
    if (takes) strip.take = 1;
    keep(&taken.e, &down[KEY_E], takes);
    if (set.items_ad && strip.state == CLOSED && in_items(pad_buttons | input_map_buttons(down))) {
        held.a = down[KEY_A], held.d = down[KEY_D];
        down[KEY_A] = down[KEY_D] = 0;
    }
    leave(0);
}

void gameplay_tweaks_reset(void) {
    plat_mutex_lock(&lock);
    stop_all();
    held.a = held.d = taken.e = taken.e_was = 0;
    pad = 0;
    plat_mutex_unlock(&lock);
}

// ---- questions
int gameplay_tweaks_available(void) {
    enter();
    return leave(set.on);
}

int gameplay_tweaks_capture_needed(void) {
    enter();
    return leave(set.on && (set.rotate || set.distance || set.items || set.map || set.weapons));
}

int gameplay_tweaks_map_zoom(void) {
    enter();
    return leave(set.on && set.map);
}

int gameplay_tweaks_strip_wheel(uint64_t buttons) {
    enter();
    return leave(set.on && (strip.state != CLOSED || (set.items && in_items(buttons))));
}

void gameplay_tweaks_init(void) { gameplay_tweaks_available(); }
