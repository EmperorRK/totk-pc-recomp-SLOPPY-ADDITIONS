// The scroll wheel in the game's own screens. The game knows no wheel, so a notch becomes what a gamepad player would
// do there: one short push of a stick, or one press. Which one goes by the screen that is open:
//
//   the map                 right stick up and down: zoom, away from the player is nearer
//   a quick strip held open right stick left and right: the item before or after
//   the Purah Pad's camera  D-pad up and down, the zoom its own guide shows
//   any other menu          left stick up and down: the row above or below
//
// Ultrahand's use of the wheel is gameplay_tweaks.c's, and while the free camera flies it zooms that.
#include "gameplay_tweaks.h"
#include "host.h"
#include "input.h"
#include "input_parts.h"
#include "input_script.h"
#include "input_wsys.h"
#include "platform/platform.h"
#include "ui/menu.h"

enum { NOWHERE, MAP, STRIP, CAMERA, MENU, PLACES };

// How long a push lasts and the rest after it, so that the game sees both. Menus look at the stick once for two of its
// frames, a strip every frame.
static const struct { uint8_t push_ms, rest_ms; } timing[PLACES] = {
    [MAP] = {100, 50}, [STRIP] = {32, 32}, [CAMERA] = {100, 50}, [MENU] = {70, 50}};
static const uint64_t MS = 1000000;

static struct {
    int place, waiting;        // notches still to come, away from the player positive
    int pushing;               // -1, 0, 1
    uint64_t next;             // when the push or the rest after it is over
    uint64_t left_at;          // when the place was left, 0 while there
} at;

static int place_of(uint64_t held) {
    if (menu_cursor_map()) return gameplay_tweaks_map_zoom() ? NOWHERE : MAP;
    // A strip is known by its screen, or by its D-pad button (with L that is the ability wheel's) and the focus. When
    // menu_cursor.c cannot tell (-1, menu_cursor = 0) the button alone has to do.
    int button = !(held >> B_L & 1) && held & (1ull << B_UP | 1ull << B_LEFT | 1ull << B_RIGHT);
    if (menu_cursor_strip() || (button && menu_cursor_shortcut())) return gameplay_tweaks_strip_wheel(held) ? NOWHERE : STRIP;
    return menu_cursor_camera() ? CAMERA : menu_cursor_menu() ? MENU : NOWHERE;
}

// Takes new notches and says which way to push now
static int push(int place, int32_t notches) {
    uint64_t now = plat_now_ns();
    if (place == NOWHERE) {
        // Between two pages of a menu there is none for a moment: what is waiting goes on in the next one
        if (!at.left_at) at.left_at = now;
        at.pushing = 0;
        if (now - at.left_at > 300 * MS) at.place = NOWHERE;
        return 0;
    }
    at.left_at = 0;
    if (place != at.place) at.place = place, at.waiting = at.pushing = 0, at.next = 0;
    if ((int64_t)notches * at.waiting < 0) at.waiting = 0;   // turned back: the player has gone too far already
    int64_t all = (int64_t)at.waiting + notches;
    at.waiting = all > 4 ? 4 : all < -4 ? -4 : (int)all;
    if (now < at.next) return at.pushing;
    if (at.pushing) {
        at.pushing = 0;
        at.next = now + timing[place].rest_ms * MS;
    } else if (at.waiting) {
        at.pushing = at.waiting > 0 ? 1 : -1;
        at.waiting -= at.pushing;
        at.next = now + timing[place].push_ms * MS;
    }
    return at.pushing;
}

int wheel_play(int may_play, int only_gamepad, uint64_t *buttons, int32_t left[2], int32_t right[2]) {
    static int only_before;
    if (only_gamepad != only_before) at.place = at.waiting = at.pushing = 0, at.next = at.left_at = 0;
    only_before = only_gamepad;
    int32_t turned = may_play ? ikb_wheel_take() : 0;     // taken also when nobody wants it, or it would come later
    if (only_gamepad) turned = 0;
    int32_t notches = turned + script_wheel_take();
    if (menu_is_open()) notches = 0;
    if (notches && freecam_state() == FREECAM_MOVE) {
        freecam_wheel(notches);
        return 0;
    }
    int by_player = turned && notches;
    if (by_player) record_wheel(turned);
    int place = place_of(*buttons), way = push(place, notches);
    switch (way ? place : NOWHERE) {
        case MAP: stick_farther(right, 0, way * STICK_FULL); break;
        case STRIP: stick_farther(right, -way * STICK_FULL, 0); break;
        case CAMERA: *buttons |= 1ull << (way > 0 ? B_UP : B_DOWN); break;
        case MENU: stick_farther(left, 0, way * STICK_FULL); break;
    }
    return by_player;
}
