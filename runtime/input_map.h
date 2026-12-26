// What each key, mouse button and gamepad button does. This part knows ids and names only: input_win.c and input_sdl.c
// turn the system's key codes into KEY_*, input.c turns SDL's gamepad buttons into PAD_*. The menu's binding rows
// (ui/binds_page.cpp) edit a copy of the map and write the bind_ lines of totk.ini; input.c takes changed lines over
// while the game runs. The player's side of it is docs/controls.md.
#pragma once
#include <stddef.h>
#include <stdint.h>

// Each list pairs an id with its name in totk.ini and in input scripts, so the two cannot drift apart. Names are part of
// players' settings: never rename one. The order is free except where a comment says that other code counts on it.

// Actions. The first sixteen are the bit numbers of the console's pad state (HidNpadButton), then come the directions of
// the two sticks (left, up, right, down each) and Shake, which only a key can have: it swings the right stick for the
// game (input.c), the gesture that takes a part off with Ultrahand.
#define INPUT_ACTIONS(X)                                                                                               \
    X(B_A, "A") X(B_B, "B") X(B_X, "X") X(B_Y, "Y") X(B_STICK_L, "LCLICK") X(B_STICK_R, "RCLICK")                      \
    X(B_L, "L") X(B_R, "R") X(B_ZL, "ZL") X(B_ZR, "ZR") X(B_PLUS, "PLUS") X(B_MINUS, "MINUS")                          \
    X(B_LEFT, "LEFT") X(B_UP, "UP") X(B_RIGHT, "RIGHT") X(B_DOWN, "DOWN")                                              \
    X(B_SL_LEFT, "LSTICK_LEFT") X(B_SL_UP, "LSTICK_UP") X(B_SL_RIGHT, "LSTICK_RIGHT") X(B_SL_DOWN, "LSTICK_DOWN")      \
    X(B_SR_LEFT, "RSTICK_LEFT") X(B_SR_UP, "RSTICK_UP") X(B_SR_RIGHT, "RSTICK_RIGHT") X(B_SR_DOWN, "RSTICK_DOWN")      \
    X(B_SHAKE, "SHAKE")

// Keys and mouse buttons. Consecutive, because key translation computes with them: the letters, the digits, the mouse
// buttons and the number pad's digits. Absent on purpose: F1, F10, F11, Escape (menu and window) and F8 (recorder).
// The punctuation keys are places on a US keyboard; what is printed there depends on the player's layout.
#define INPUT_KEYS(X)                                                                                                  \
    X(KEY_A, "a") X(KEY_B, "b") X(KEY_C, "c") X(KEY_D, "d") X(KEY_E, "e") X(KEY_F, "f") X(KEY_G, "g") X(KEY_H, "h")    \
    X(KEY_I, "i") X(KEY_J, "j") X(KEY_K, "k") X(KEY_L, "l") X(KEY_M, "m") X(KEY_N, "n") X(KEY_O, "o") X(KEY_P, "p")    \
    X(KEY_Q, "q") X(KEY_R, "r") X(KEY_S, "s") X(KEY_T, "t") X(KEY_U, "u") X(KEY_V, "v") X(KEY_W, "w") X(KEY_X, "x")    \
    X(KEY_Y, "y") X(KEY_Z, "z")                                                                                        \
    X(KEY_0, "0") X(KEY_1, "1") X(KEY_2, "2") X(KEY_3, "3") X(KEY_4, "4") X(KEY_5, "5") X(KEY_6, "6") X(KEY_7, "7")    \
    X(KEY_8, "8") X(KEY_9, "9")                                                                                        \
    X(KEY_SPACE, "space") X(KEY_TAB, "tab") X(KEY_LSHIFT, "lshift") X(KEY_LCTRL, "lctrl")                              \
    X(KEY_UP, "up") X(KEY_DOWN, "down") X(KEY_LEFT, "left") X(KEY_RIGHT, "right")                                      \
    X(KEY_MOUSE_L, "mouse_l") X(KEY_MOUSE_R, "mouse_r") X(KEY_MOUSE_M, "mouse_m") X(KEY_MOUSE_X1, "mouse_x1")          \
    X(KEY_MOUSE_X2, "mouse_x2")                                                                                        \
    X(KEY_ENTER, "enter") X(KEY_BACKSPACE, "backspace") X(KEY_RSHIFT, "rshift") X(KEY_RCTRL, "rctrl")                  \
    X(KEY_LALT, "lalt") X(KEY_CAPSLOCK, "capslock") X(KEY_INSERT, "insert") X(KEY_DELETE, "delete")                    \
    X(KEY_HOME, "home") X(KEY_END, "end") X(KEY_PAGEUP, "pageup") X(KEY_PAGEDOWN, "pagedown")                          \
    X(KEY_F2, "f2") X(KEY_F3, "f3") X(KEY_F4, "f4") X(KEY_F5, "f5") X(KEY_F6, "f6") X(KEY_F7, "f7") X(KEY_F9, "f9")    \
    X(KEY_F12, "f12")                                                                                                  \
    X(KEY_NUM0, "num0") X(KEY_NUM1, "num1") X(KEY_NUM2, "num2") X(KEY_NUM3, "num3") X(KEY_NUM4, "num4")                \
    X(KEY_NUM5, "num5") X(KEY_NUM6, "num6") X(KEY_NUM7, "num7") X(KEY_NUM8, "num8") X(KEY_NUM9, "num9")                \
    X(KEY_NUM_ADD, "num_add") X(KEY_NUM_SUB, "num_sub") X(KEY_NUM_MUL, "num_mul") X(KEY_NUM_DIV, "num_div")            \
    X(KEY_NUM_DECIMAL, "num_decimal")                                                                                  \
    X(KEY_MINUS, "minus") X(KEY_EQUALS, "equals") X(KEY_LBRACKET, "lbracket") X(KEY_RBRACKET, "rbracket")              \
    X(KEY_SEMICOLON, "semicolon") X(KEY_APOSTROPHE, "apostrophe") X(KEY_COMMA, "comma") X(KEY_PERIOD, "period")        \
    X(KEY_SLASH, "slash") X(KEY_BACKSLASH, "backslash") X(KEY_GRAVE, "grave")

// Gamepad buttons by where they are, not by their label. ZL and ZR are the analog triggers. The paddles are the buttons
// on the back of some pads, touchpad the click of a PlayStation touchpad, capture the extra small button (Capture on a
// Pro Controller, Share on an Xbox Series pad, the microphone button of a DualSense). No Switch button uses those last
// six unless the player binds them; a pad without one just never reports it.
#define INPUT_PADS(X)                                                                                                  \
    X(PAD_SOUTH, "south") X(PAD_EAST, "east") X(PAD_WEST, "west") X(PAD_NORTH, "north")                                \
    X(PAD_LSTICK, "lstick") X(PAD_RSTICK, "rstick") X(PAD_L, "l") X(PAD_R, "r") X(PAD_START, "start")                  \
    X(PAD_BACK, "back") X(PAD_DPAD_LEFT, "dpad_left") X(PAD_DPAD_UP, "dpad_up") X(PAD_DPAD_RIGHT, "dpad_right")        \
    X(PAD_DPAD_DOWN, "dpad_down") X(PAD_ZL, "zl") X(PAD_ZR, "zr")                                                      \
    X(PAD_LPADDLE1, "lpaddle1") X(PAD_RPADDLE1, "rpaddle1") X(PAD_LPADDLE2, "lpaddle2") X(PAD_RPADDLE2, "rpaddle2")    \
    X(PAD_TOUCHPAD, "touchpad") X(PAD_CAPTURE, "capture")

#define INPUT_ID(id, name) id,
enum { INPUT_ACTIONS(INPUT_ID) ACTION_COUNT };
enum { KEY_NONE, INPUT_KEYS(INPUT_ID) KEY_COUNT };
enum { PAD_NONE, INPUT_PADS(INPUT_ID) PAD_COUNT };
#undef INPUT_ID

// The Home / Guide button has no name for bind lines, as Steam and the system often keep it for themselves. Hotkey
// combinations take it ("guide" or "home", input.c), and the menu can label it.
enum { PAD_GUIDE = PAD_COUNT };

// Where a gamepad has the Switch's A, B, X and Y (pad_layout). Nintendo: A east, B south, X north, Y west, as on a
// Switch. Xbox: A south, B east, X west, Y north, so that every letter is on the button an Xbox pad prints it on.
// Western: A and B as Xbox has them, X and Y as Nintendo has them.
enum { PAD_LAYOUT_NINTENDO, PAD_LAYOUT_XBOX, PAD_LAYOUT_WESTERN, PAD_LAYOUT_COUNT };

// Room for one action's keys and pad entries (an action holds each at most once), and for a bind line. A longer line is
// read up to INPUT_BINDING_TEXT_MAX - 1 characters; every key and every pad entry together take less than half of that.
enum { INPUT_BINDING_MAX = 96, INPUT_PAD_BINDING_MAX = 48, INPUT_BINDING_TEXT_MAX = 4096 };

// Per action the keys and the gamepad entries that press it, in the order the player gave them. A gamepad entry is
// either a button (PAD_*), the same one in every layout, or "the face button that is A" (B, X, Y): PAD_LETTER plus the
// action. The second kind is looked up in the layout in use at every press, so changing the layout moves such a
// binding, the defaults and remapped face buttons included, without rewriting the map.
enum { PAD_LETTER = 0x80 };
typedef struct {
    uint8_t nkeys, npads;
    uint8_t keys[INPUT_BINDING_MAX];
    uint8_t pads[INPUT_PAD_BINDING_MAX];
} ActionBinds;
typedef struct InputMap { ActionBinds of[ACTION_COUNT]; } InputMap;

// The map in effect; input.c guards it with its lock.
extern InputMap input_map;
void input_map_reset(void);   // to the defaults

// Names; NULL for an id that has none. The way back ignores case and gives KEY_NONE or PAD_NONE for an unknown name.
const char *input_action_name(int action);
const char *input_key_name(int key);
const char *input_pad_name(int pad);
int input_key_id(const char *name);
int input_pad_id(const char *name);

// Gives the action named `button` the bindings in `list`, a comma separated list of
//   key:<name>, pad:<name>      a key or mouse button, a gamepad button
//   pad:face_a .. pad:face_y    the face button the layout has for that letter
//   key:default, pad:default    the default keys, the default gamepad button
//   none                        nothing
// The list replaces everything the action had: a side it does not mention ends up empty. Stick directions and SHAKE take
// keys only. Entries that make no sense are logged and left out. Returns 0, changing nothing, when none is left.
int input_map_bind(const char *button, const char *list);
// Builds the map from the bind_<action> settings. An action without a usable line has its defaults, except for keys that
// some line uses: with bind_X = key:t, T is X and no longer Y as well.
void input_map_configure(void);

// What is pressed. down[id] is nonzero for everything held.
uint64_t input_map_buttons(const uint8_t down[KEY_COUNT]);                   // the sixteen button bits, from the keyboard
uint64_t input_map_pad_buttons(const uint8_t down[PAD_COUNT], int layout);   // the same from a gamepad
int input_map_held(const uint8_t down[KEY_COUNT], int action);               // whether a key of the action is held
// The stick (0 left, 1 right) the direction keys push, x right and y up; opposite keys cancel, a diagonal is no longer
// than a straight push.
void input_map_stick(const uint8_t down[KEY_COUNT], int stick, int32_t out[2]);

// Editing a copy of the map, for the menu. Lists keep the player's order and return how many they wrote (at most max).
int input_map_keys_of(const InputMap *m, int action, uint8_t *out, int max);
int input_map_pads_of(const InputMap *m, int action, int layout, uint8_t *out, int max);
// Puts key in place `slot` of the action's keys (at the end when it has fewer), or takes that place away for KEY_NONE.
// Every other action loses the key; returns the last of those, or -1.
int input_map_set_key(InputMap *m, int action, int slot, int key);
// Makes pad, as pressed in layout, the action's only gamepad button; PAD_NONE leaves it without one. Actions that had
// that button get the action's previous first one instead; returns the last of those, or -1. A face button is stored by
// its letter, so the other layouts follow. Once every action has its default button in `layout` again, the defaults
// return as a whole, which also drops entries that only another layout shows.
int input_map_set_pad(InputMap *m, int action, int layout, int pad);
// The bind_ line for the action's bindings; empty when they are the defaults and no line is needed. Always terminated.
void input_map_line(const InputMap *m, int action, char *out, size_t n);

// Settings that pick one of a few things.
// pad_layout: nintendo, xbox or western. xbox_prompts, from version 0.1.9, is nintendo with Xbox prompts. Anything else
// (auto) goes by the pad: Nintendo when its east button is labelled A, else Xbox.
int input_pad_layout_pick(const char *setting, int east_labelled_a);
// pad_background: whether the gamepad plays on while another window is in front. 1 or 0 decide. Otherwise yes, except
// under Steam, whose overlay and menus take the focus and want the gamepad for themselves.
int input_pad_background_pick(const char *setting, int under_steam);
// prompts: whose buttons the game's hints show; without a setting Nintendo's (or Xbox with xbox_prompts, above).
enum { PROMPTS_NINTENDO, PROMPTS_XBOX, PROMPTS_PLAYSTATION, PROMPTS_PC };
int input_prompts_pick(const char *prompts, const char *pad_layout);
// The folder of replacement files for those prompts (tools/make_romfs_patches.py makes them, rom_patches.c rom_patches_load reads
// them), NULL for the game's own. One per layout, since a hint names the button that really does it. The files are read
// before a gamepad is open, so auto counts as Xbox; a pad with Nintendo labels has every letter on its own label too.
const char *input_prompts_folder(int prompts, const char *pad_layout);

// Sticks. All values are x right and y up, full deflection 32767.
// Mouse travel (counts, down positive) over dt_s seconds as a stick: full at 3000 / sens counts a second, never beyond the circle.
void input_mouse_stick(int32_t dx, int32_t dy, double dt_s, float sens, int32_t out[2]);
// A gamepad stick with a round dead zone (a fraction of full deflection). It starts from 0 at the zone's edge and still
// reaches full.
void input_pad_stick(int32_t x, int32_t y, float dead, int32_t out[2]);
// The dead zone set for a stick (0 left, 1 right): its own setting if it has one, else the common one; 0 to 0.5.
float input_pad_deadzone(int stick);
double input_stick_percent(int32_t x, int32_t y);   // distance from the centre, 100 at the end of an axis
