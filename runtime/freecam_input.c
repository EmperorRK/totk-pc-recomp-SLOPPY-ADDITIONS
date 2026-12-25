// The controls of the free camera (freecam_input.h). docs/controls.md has the player's side of them.
#include "freecam_input.h"

#include <string.h>

#include "cfg.h"
#include "freecam_press.h"
#include "input.h"
#include "input_wsys.h"
#include "platform/platform.h"
#include "screenshot.h"
#include "ui/menu.h"
#include "ui_text.h"

void vk_color_look_next(void);   // vk_color_grade.c

#define FREECAM(name) {{"TOTK_FREECAM" name "_KEY", 0, 0}, {"TOTK_FREECAM" name "_PAD", 0, 0}}
typedef struct { HotSetting key, combo; } Control;
static Control camera = FREECAM(""), warp = FREECAM("_WARP"), slow = FREECAM("_SLOW");

static int key_down(const HotInput *in, Control *c) {
    int key = in->keys ? key_setting(&c->key) : KEY_NONE;
    return key != KEY_NONE && ikb_down(key);
}
static int whole(const HotInput *in, uint32_t combo) { return combo && combo_held(in, combo) == combo; }

// ---- what is pressed in flight, one thing for each press

static void go_back(void) { freecam_back(); }
static void undo_warp(void) {
    if (!freecam_warp_undo() && freecam_state() == FREECAM_MOVE) menu_toast(UI_FREECAM_UNDO_NONE, 2000);
}
static void add_path_key(void) {
    if (freecam_path_playing()) return;   // it would bend the path under way
    int keys = freecam_path_add_key();
    if (keys) menu_toast_value(UI_FREECAM_KEY_ADDED, keys, 1500);
    else if (freecam_path_count()) menu_toast(UI_FREECAM_PATH_FULL, 2500);
}
static void play_path(void) {
    // Without a word when it starts: that would be in the video somebody makes of it
    if (freecam_path_playing()) freecam_path_play(0);
    else if (freecam_path_count() >= 2) freecam_path_play(1);
    else menu_toast(UI_FREECAM_PATH_SHORT, 2500);
}
static void say_view(int slot, int good, int bad) {
    if (slot < 0) menu_toast(bad, 2500);
    else menu_toast_value(good, slot + 1, 1500);
}
static void next_view(void) { say_view(freecam_view_next(), UI_FREECAM_VIEW_NOW, UI_FREECAM_VIEW_NONE); }
static void save_view(void) { say_view(freecam_view_save_free(), UI_FREECAM_VIEW_KEPT, UI_FREECAM_VIEW_FULL); }
static void lock_on(void) { freecam_subject_toggle(); }
static void record_flight(void) {
    FreecamFlightInfo flight;
    freecam_flight_info(&flight);
    freecam_flight_record(!flight.recording);
}
static void play_flight(void) {
    FreecamFlightInfo flight;
    freecam_flight_info(&flight);
    if (!freecam_flight_play(!flight.playing)) menu_toast(UI_FREECAM_FLIGHT_NONE, 2500);
}

enum { UNDO = 1, EXIT = 9 };
static struct { Control is; void (*act)(void); uint8_t combo_was, key_was; } presses[] = {
    {FREECAM("_BACK"), go_back, 0, 0},
    [UNDO] = {FREECAM("_UNDO"), undo_warp, 0, 0},
    {FREECAM("_PATH_ADD"), add_path_key, 0, 0},
    {FREECAM("_PATH_PLAY"), play_path, 0, 0},
    {FREECAM("_VIEW_NEXT"), next_view, 0, 0},
    {FREECAM("_VIEW_SAVE"), save_view, 0, 0},
    {FREECAM("_LOCK"), lock_on, 0, 0},
    {FREECAM("_FLIGHT_REC"), record_flight, 0, 0},
    {FREECAM("_FLIGHT_PLAY"), play_flight, 0, 0},
    [EXIT] = {FREECAM("_EXIT"), NULL, 0, 0},   // done at once, by freecam_input_step
};
enum { PRESSES = sizeof presses / sizeof *presses };

static uint32_t fresh_presses(const HotInput *in) {
    int state = freecam_state();
    uint32_t fresh = 0;
    for (int i = 0; i < PRESSES; i++) {
        Control *c = &presses[i].is;
        uint32_t combo = combo_setting(&c->combo);
        int combo_now = whole(in, combo), key_now = key_down(in, c);
        int by_combo = combo_now && !presses[i].combo_was, by_key = key_now && !presses[i].key_was;
        presses[i].combo_was = (uint8_t)combo_now;
        presses[i].key_was = (uint8_t)key_now;
        int works = state == FREECAM_MOVE;
        if (i == EXIT) {
            works = state != FREECAM_OFF;
            // On the camera's own button it would leave at the press that is to lock the view
            if (combo == combo_setting(&camera.combo)) by_combo = 0;
            if (key_setting(&c->key) == key_setting(&camera.key)) by_key = 0;
        }
        // Undo is for the moment after a teleport, when Link is played again. Only its key: the buttons are the game's
        if ((works && (by_combo || by_key)) || (i == UNDO && by_key)) fresh |= 1u << i;
    }
    return fresh;
}

int freecam_input_claims(uint32_t combo) {
    if (!freecam_available()) return 0;
    return combo == combo_setting(&camera.combo) ||
           (freecam_state() != FREECAM_OFF && combo == combo_setting(&presses[EXIT].is.combo));
}

// ---- the photo buttons in flight: A a picture, Y the next color look, X the next guide lines. A press with a trigger
// held is not for them, the teleport's combination has a face button too.

static uint64_t photo_was = ~0ull;   // what is held as the flight starts does not count

static uint64_t photo_presses(uint64_t buttons) {
    uint64_t now = buttons & (1ull << B_A | 1ull << B_X | 1ull << B_Y), fresh = now & ~photo_was;
    photo_was = now;
    int trigger = (buttons >> B_ZL | buttons >> B_ZR) & 1;
    return trigger || !cfg_bool("TOTK_FREECAM_PHOTO_BUTTONS") ? 0 : fresh;
}

static void next_guides(void) {
    static const char *const next[][2] = {{"off", "thirds"}, {"thirds", "golden"}, {"golden", "cross"}};
    const char *now = cfg_value("TOTK_FREECAM_GUIDES"), *to = "off";
    for (int i = 0; i < 3; i++)
        if (!strcmp(now, next[i][0])) to = next[i][1];
    cfg_set("TOTK_FREECAM_GUIDES", to);
    cfg_save();
}

// ---- one poll

static FcPress camera_combo, camera_key;
static uint8_t shoulder_was[2] = {1, 1};

// The camera's own combination and key: a tap switches it, holding leaves it (freecam_press.h). Returns the
// combination while it is held, from the moment it was whole until its last button is up.
static uint32_t switch_or_leave(const HotInput *in, int off_limits) {
    static int holding, parted;   // parted: a button of it is up again, which ends the press but not the holding
    uint32_t combo = combo_setting(&camera.combo), held = combo_held(in, combo);
    holding = combo && (held == combo || (holding && held));
    parted = holding && (parted || held != combo);
    uint64_t now = plat_now_ns();
    for (int i = 0; i < 2; i++) {
        int on = freecam_state() != FREECAM_OFF;
        int wish = i ? fcb_step(&camera_key, key_down(in, &camera), on, off_limits || !ikb_foreground(), now)
                     : fcb_step(&camera_combo, holding && !parted, on, off_limits, now);
        if (wish == FCB_SWITCH) freecam_switch();
        if (wish == FCB_LEAVE) freecam_leave();
    }
    return holding ? combo : 0;
}

// The teleport: 1 when Link is on his way, which also ends the flight. *by_combo: the combination is held.
static int teleport(const HotInput *in, int *by_combo) {
    static int holding, key_was;
    uint32_t wanted = combo_setting(&warp.combo), held = combo_held(in, wanted);
    int now = wanted && held == wanted, key = key_down(in, &warp);
    int pressed = (now && !holding) || (key && !key_was);
    holding = now || (holding && held);
    key_was = key;
    *by_combo = holding;
    return pressed && freecam_state() == FREECAM_MOVE && freecam_warp_request();
}

static float trigger(int16_t axis, int pressed) {   // 0 to 1; the first twentieth is play
    float way = (float)axis / 32767;
    return pressed ? 1 : way < 0.05f ? 0 : (way - 0.05f) / 0.95f;
}

// Returns the photo buttons pressed
static uint64_t fly(const HotInput *in, const int16_t triggers[2], float turn, uint64_t buttons, const int32_t left[2],
                    const int32_t right[2]) {
#define ON(button) ((int)(buttons >> (button) & 1))
    const float full = 32767;
    int both = ON(B_ZL) && ON(B_ZR);   // the D-pad belongs to hotkeys then
    FreecamPad pad = {
        .lx = left[0] / full, .ly = left[1] / full, .rx = right[0] / full, .ry = right[1] / full,
        .lt = trigger(triggers[0], ON(B_ZL)), .rt = trigger(triggers[1], ON(B_ZR)),
        .roll = both ? 0 : ON(B_RIGHT) - ON(B_LEFT), .fov = both ? 0 : ON(B_DOWN) - ON(B_UP),
        .slow = whole(in, combo_setting(&slow.combo)) || key_down(in, &slow),
    };
    freecam_pad(&pad);
    const int shoulder[2] = {ON(B_L), ON(B_R)};
#undef ON
    for (int i = 0; i < 2; i++) {
        if (shoulder[i] && !shoulder_was[i]) freecam_speed_click(i);
        shoulder_was[i] = (uint8_t)shoulder[i];
    }
    // The mouse as it moved. When it plays the right stick instead nothing is left to take here.
    if (ikb_captured() && ikb_foreground() && input_cursor_allowed()) {
        int32_t dx, dy;
        ikb_mouse_take(&dx, &dy);
        if (dx || dy) freecam_mouse(dx * turn, dy * turn);
    }
    return photo_presses(buttons);
}

uint64_t freecam_input_step(const HotInput *in, const int16_t triggers[2], float turn, int off_limits,
                            uint64_t *buttons, int32_t left[2], int32_t right[2]) {
    static int available = -1;
    if (available < 0) available = freecam_available();
    if (!available) return 0;

    uint32_t own = switch_or_leave(in, off_limits);
    uint32_t fresh = fresh_presses(in);
    if (off_limits) fresh = 0;
    // A press that ended the flight, by teleport or exit: nothing reaches the game until it is let go, or Link would
    // act on it at once
    static struct { Control *until; int combo; } silent;   // its key is up, and its combination if that was it
    if (fresh >> EXIT & 1 && freecam_leave()) {
        silent.until = &presses[EXIT].is;
        silent.combo = 1;
        camera_combo.armed = camera_key.armed = 0;   // the exit may share buttons with them: letting go is no tap now
    }
    uint64_t to_do = fresh & ~(1u << EXIT);

    int flying = !off_limits;
    if (flying) {
        int by_combo;
        if (teleport(in, &by_combo)) silent.until = &warp, silent.combo = by_combo;
        if (silent.until && !(silent.combo && combo_held(in, combo_setting(&silent.until->combo))) && !key_down(in, silent.until))
            silent.until = NULL;
        flying = !silent.until && freecam_state() == FREECAM_MOVE;
    } else if (freecam_state() == FREECAM_MOVE) freecam_pad(&(FreecamPad){0});   // it stops where it is
    if (flying) to_do |= fly(in, triggers, turn, *buttons, left, right) << PRESSES;
    else {
        shoulder_was[0] = shoulder_was[1] = 1;   // held as the flight starts is no click
        photo_was = ~0ull;
    }
    if (off_limits) return to_do;
    if (flying || silent.until) *buttons = 0, left[0] = left[1] = right[0] = right[1] = 0;
    else *buttons &= ~combo_buttons(own, in->layout);
    return to_do;
}

void freecam_input_act(uint64_t to_do) {
    uint64_t photo = to_do >> PRESSES;
    if (photo >> B_A & 1) screenshot_request();
    if (photo >> B_Y & 1) vk_color_look_next();
    if (photo >> B_X & 1) next_guides();
    for (int i = 0; i < PRESSES; i++)
        if (to_do >> i & 1 && presses[i].act) presses[i].act();
}
