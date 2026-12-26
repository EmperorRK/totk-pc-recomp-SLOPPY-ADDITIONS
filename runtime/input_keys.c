// Keys and mouse buttons on their way to the bindings: which of them are meant for the game at all, what a click means
// while something on screen takes clicks, and the direction keys as sticks.
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "hotkeys.h"
#include "input.h"
#include "input_parts.h"
#include "input_wsys.h"

// A mouse button works while the game holds the mouse. The click that brought the window to the front is still down when
// the hold begins, so what is down then waits until it was up once. Holds are told apart by their number, since the
// focus can go and come back between two polls.
//
// Without a hold, a menu of the game may have the pointer (menu_cursor.c). Left and right are its own there; the other
// buttons keep their bindings, with which they can turn its pages.
void keys_read(KeysNow *k) {
    static uint8_t seen[KEY_COUNT], waiting[KEY_COUNT];
    static unsigned known;   // the hold whose first look has been
    float x, y;
    unsigned hold = ikb_capture_generation();
    *k = (KeysNow){.held = ikb_captured()};
    int others = k->held || (menu_cursor_pointer() && ikb_pointer(&x, &y));
    for (int i = KEY_NONE + 1; i < KEY_COUNT; i++) {
        int down = ikb_down(i) != 0;
        k->any |= down;
        k->fresh |= down && !seen[i];
        seen[i] = (uint8_t)down;
        k->down[i] = (uint8_t)down;
    }
    // The mouse may have been taken or let go of while the keys were read. Nobody can say then which buttons came
    // first, so none counts; a new hold has a new number, and its first look is the next poll's.
    int settled = k->held == ikb_captured() && hold == ikb_capture_generation();
    for (int i = KEY_MOUSE_L; i <= KEY_MOUSE_X2; i++) {
        int main_button = i == KEY_MOUSE_L || i == KEY_MOUSE_R;
        waiting[i] = seen[i] && (waiting[i] || (k->held && hold != known));
        if (!settled || waiting[i] || !(main_button ? k->held : others)) k->down[i] = 0;
    }
    if (k->held) known = hold;
}

// A press means one thing from start to end. A button held while a dialogue opens does not skip its first line, and the
// click that closes the last one does not end as a blow.
//   Map: left is A at the cursor, which the mouse moves (map_click).
//   Dialogue: left is B, which hurries the text and turns to the next, right is A (dialogue_click). Its answers have the
//   pointer, so menu_cursor.c sees to clicks on those.
uint64_t keys_clicks(uint8_t *down) {
    enum { UP, BOUND, IS_A, IS_B };
    static uint8_t means[2];
    static const uint8_t button[2] = {KEY_MOUSE_L, KEY_MOUSE_R}, answer[2] = {IS_B, IS_A};
    uint64_t pressed = 0;
    for (int i = 0; i < 2; i++) {
        uint8_t *is_down = &down[button[i]];
        if (!*is_down) means[i] = UP;
        else if (means[i] == UP)
            means[i] = i == 0 && menu_cursor_map() && cfg_bool("TOTK_MAP_CLICK") ? IS_A
                       : menu_cursor_dialogue()                                  ? answer[i]
                                                                                 : BOUND;
        if (means[i] <= BOUND) continue;
        *is_down = 0;
        pressed |= 1ull << (means[i] == IS_A ? B_A : B_B);
    }
    return pressed;
}

// A key is down or up, so Link runs wherever it sends him. With walk_key held the keyboard tilts its sticks by
// walk_scale only, and he walks. The default is a little over half because the game also gets the direction as a button
// from half way on (input.c): exactly half would fall one short of it.
void keys_sticks(const uint8_t *down, int32_t left[2], int32_t right[2]) {
    static HotSetting setting = {"TOTK_WALK_KEY", 0, 0};
    static unsigned known;
    static int shown_key = KEY_NONE;
    static float scale, shown_scale;
    int key = key_setting(&setting);
    unsigned version = cfg_version() + 1;
    if (known != version) {
        static const float usual = 0.51f;
        scale = (float)cfg_double("TOTK_WALK_SCALE");
        if (!(scale >= 0.2f && scale <= 0.9f)) scale = usual;
        if (key != shown_key || scale != (known ? shown_scale : usual))
            rt_log("input: walk key %s, keyboard sticks at %.0f%% of their tilt (mouse and gamepad unchanged)",
                   key == KEY_NONE ? "off" : input_key_name(key), scale * 100);
        shown_key = key;
        shown_scale = scale;
        known = version;
    }
    int32_t *const sticks[2] = {left, right};
    for (int i = 0; i < 2; i++) {
        input_map_stick(down, i, sticks[i]);
        if (key == KEY_NONE || !down[key]) continue;
        for (int axis = 0; axis < 2; axis++) sticks[i][axis] = (int32_t)(sticks[i][axis] * scale);
    }
}
