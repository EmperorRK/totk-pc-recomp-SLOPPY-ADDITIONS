// The menu's ears on an SDL window: gfx_window_sdl.c's event loop hands every event to menu_sdl_event after input_sdl_event
// (where Esc also lets go of the mouse), on the window thread. menu_win.cpp is the same for a Windows window; what a key does
// is decided for both in window_keys.h.
//
// The menu only gets keys and mouse while it is open, and input_menu keeps the game quiet meanwhile. SDL measures the
// mouse in window units, the menu in pixels.
#include <SDL3/SDL.h>

#include "ui/menu_input.h"
#include "ui/window_keys.h"

extern "C" {
#include "input_sdl.h"
#include "ui/menu.h"
}

// The keys the menu has a use for, by their place on the keyboard: moving about, its shortcuts, and whatever can be typed
// into a row (option_rows.cpp entry_char and poll_typed_char). Left and right Shift, Ctrl and Enter are one key each.
static const KeyRun kKeys[] = {
    {SDL_SCANCODE_LEFT, 1, ImGuiKey_LeftArrow}, {SDL_SCANCODE_UP, 1, ImGuiKey_UpArrow},
    {SDL_SCANCODE_RIGHT, 1, ImGuiKey_RightArrow}, {SDL_SCANCODE_DOWN, 1, ImGuiKey_DownArrow},
    {SDL_SCANCODE_PAGEUP, 1, ImGuiKey_PageUp}, {SDL_SCANCODE_PAGEDOWN, 1, ImGuiKey_PageDown},
    {SDL_SCANCODE_HOME, 1, ImGuiKey_Home}, {SDL_SCANCODE_END, 1, ImGuiKey_End},
    {SDL_SCANCODE_TAB, 1, ImGuiKey_Tab}, {SDL_SCANCODE_RETURN, 1, ImGuiKey_Enter}, {SDL_SCANCODE_KP_ENTER, 1, ImGuiKey_Enter},
    {SDL_SCANCODE_ESCAPE, 1, ImGuiKey_Escape}, {SDL_SCANCODE_SPACE, 1, ImGuiKey_Space},
    {SDL_SCANCODE_BACKSPACE, 1, ImGuiKey_Backspace}, {SDL_SCANCODE_DELETE, 1, ImGuiKey_Delete},
    {SDL_SCANCODE_LSHIFT, 1, ImGuiKey_LeftShift}, {SDL_SCANCODE_RSHIFT, 1, ImGuiKey_LeftShift},
    {SDL_SCANCODE_LCTRL, 1, ImGuiKey_LeftCtrl}, {SDL_SCANCODE_RCTRL, 1, ImGuiKey_LeftCtrl},
    {SDL_SCANCODE_A, 26, ImGuiKey_A},
    {SDL_SCANCODE_1, 9, ImGuiKey_1}, {SDL_SCANCODE_0, 1, ImGuiKey_0},   // SDL has the 0 after the 9, as the keyboard does
    {SDL_SCANCODE_KP_1, 9, ImGuiKey_Keypad1}, {SDL_SCANCODE_KP_0, 1, ImGuiKey_Keypad0},
    {SDL_SCANCODE_PERIOD, 1, ImGuiKey_Period}, {SDL_SCANCODE_MINUS, 1, ImGuiKey_Minus},
    {SDL_SCANCODE_APOSTROPHE, 1, ImGuiKey_Apostrophe},
    {SDL_SCANCODE_KP_PERIOD, 1, ImGuiKey_KeypadDecimal}, {SDL_SCANCODE_KP_MINUS, 1, ImGuiKey_KeypadSubtract},
    {SDL_SCANCODE_KP_MULTIPLY, 1, ImGuiKey_KeypadMultiply},
};

static void key(const SDL_KeyboardEvent &e) {
    KeyPress press = {KeyPress::OTHER, e.repeat, (e.mod & SDL_KMOD_CTRL) != 0, (e.mod & SDL_KMOD_ALT) != 0,
                      (e.mod & SDL_KMOD_SHIFT) != 0};
    switch (e.scancode) {
    case SDL_SCANCODE_F1: press.key = KeyPress::F1; break;
    case SDL_SCANCODE_F8: press.key = KeyPress::F8; break;
    case SDL_SCANCODE_F10: press.key = KeyPress::F10; break;
    case SDL_SCANCODE_F11: press.key = KeyPress::F11; break;
    case SDL_SCANCODE_ESCAPE: press.key = KeyPress::ESCAPE; break;
    default: break;
    }
    const bool down = e.type == SDL_EVENT_KEY_DOWN;
    const MenuAct act = down ? menu_act_of(press, menu_takes_text()) : MenuAct::NONE;
    if (act != MenuAct::NONE) return menu_do(act);
    if (!menu_takes_text()) return;
    if (const int k = menu_key_of(kKeys, e.scancode)) menu_event_key(k, down);
}

static void mouse_button(const SDL_MouseButtonEvent &e, float density) {
    static const Uint8 order[] = {SDL_BUTTON_LEFT, SDL_BUTTON_RIGHT, SDL_BUTTON_MIDDLE};   // as menu_event_mouse_button counts
    for (int i = 0; i < 3; i++) {
        if (order[i] != e.button) continue;
        menu_event_mouse_pos(e.x * density, e.y * density);   // first: the press may be the first the menu hears of the mouse
        menu_event_mouse_button(i, e.type == SDL_EVENT_MOUSE_BUTTON_DOWN);
    }
}

// SDL sends typed text only between SDL_StartTextInput and SDL_StopTextInput: on while the menu is open, for its
// search field. Checked before and after every event, so the first key after F1 is not lost.
static void text_input_sync(void) {
    static bool on;
    bool want = menu_takes_text() != 0;
    SDL_Window *w = gfx_window_sdl();
    if (want == on || !w) return;
    if (want) SDL_StartTextInput(w);
    else SDL_StopTextInput(w);
    on = want;
}

static void typed(const char *text) {   // UTF-8 to code points
    for (const unsigned char *p = (const unsigned char *)text; p && *p;) {
        unsigned c = *p, n = c < 0x80 ? 0 : c < 0xE0 ? 1 : c < 0xF0 ? 2 : 3;
        c &= n ? 0x3Fu >> n : 0x7Fu;
        p++;
        for (; n && (*p & 0xC0) == 0x80; n--) c = c << 6 | (*p++ & 0x3F);
        if (c >= 0x20 && c != 0x7f) menu_event_char(c);
    }
}

static void hear(const SDL_Event &e) {
    const float density = (float)gfx_window_sdl_density();
    switch (e.type) {
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP: return key(e.key);
    case SDL_EVENT_WINDOW_FOCUS_GAINED: return menu_event_focus(1);
    case SDL_EVENT_WINDOW_FOCUS_LOST: return menu_event_focus(0);
    case SDL_EVENT_TEXT_INPUT:
        if (menu_takes_text()) typed(e.text.text);
        return;
    }
    if (!menu_is_open()) return;
    switch (e.type) {
    case SDL_EVENT_MOUSE_MOTION: return menu_event_mouse_pos(e.motion.x * density, e.motion.y * density);
    case SDL_EVENT_MOUSE_WHEEL: return menu_event_wheel(e.wheel.x, e.wheel.y);
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP: return mouse_button(e.button, density);
    }
}

extern "C" void menu_sdl_event(const SDL_Event *e) {
    text_input_sync();
    hear(*e);
    text_input_sync();
}
