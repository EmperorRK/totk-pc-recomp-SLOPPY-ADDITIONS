// The menu's ears on a Windows window: gfx_window_win.c's window procedure asks menu_window_msg first, on the window thread.
// menu_sdl.cpp is the same for an SDL window; what a key does is decided for both in window_keys.h.
//
// input_window_msg has seen the message before (Esc also lets go of the mouse there). The menu only gets keys and mouse while
// it is open. The game does not depend on these messages: input_win.c polls the keyboard, and input_menu keeps it quiet
// while the menu is open.
#include <windows.h>
#include <windowsx.h>

#include "ui/menu_input.h"
#include "ui/window_keys.h"

extern "C" {
#include "input_win.h"
#include "ui/menu.h"
}

// The keys the menu has a use for: moving about, its shortcuts, and whatever can be typed into a row (option_rows.cpp
// entry_char and poll_typed_char). ImGui is not told which Shift or Ctrl it was; Windows does not say it here.
static const KeyRun kKeys[] = {
    {VK_LEFT, 1, ImGuiKey_LeftArrow}, {VK_UP, 1, ImGuiKey_UpArrow},
    {VK_RIGHT, 1, ImGuiKey_RightArrow}, {VK_DOWN, 1, ImGuiKey_DownArrow},
    {VK_PRIOR, 1, ImGuiKey_PageUp}, {VK_NEXT, 1, ImGuiKey_PageDown},
    {VK_HOME, 1, ImGuiKey_Home}, {VK_END, 1, ImGuiKey_End},
    {VK_TAB, 1, ImGuiKey_Tab}, {VK_RETURN, 1, ImGuiKey_Enter}, {VK_ESCAPE, 1, ImGuiKey_Escape}, {VK_SPACE, 1, ImGuiKey_Space},
    {VK_BACK, 1, ImGuiKey_Backspace}, {VK_DELETE, 1, ImGuiKey_Delete},
    {VK_SHIFT, 1, ImGuiKey_LeftShift}, {VK_CONTROL, 1, ImGuiKey_LeftCtrl},
    {'A', 26, ImGuiKey_A}, {'0', 10, ImGuiKey_0}, {VK_NUMPAD0, 10, ImGuiKey_Keypad0},
    {VK_OEM_PERIOD, 1, ImGuiKey_Period}, {VK_OEM_MINUS, 1, ImGuiKey_Minus}, {VK_OEM_7, 1, ImGuiKey_Apostrophe},
    {VK_DECIMAL, 1, ImGuiKey_KeypadDecimal}, {VK_SUBTRACT, 1, ImGuiKey_KeypadSubtract},
    {VK_MULTIPLY, 1, ImGuiKey_KeypadMultiply},
};

static bool held(int vk) { return GetKeyState(vk) < 0; }

static MenuAct act_of(WPARAM vk, LPARAM info) {
    KeyPress press = {};
    switch (vk) {
    case VK_F1: press.key = KeyPress::F1; break;
    case VK_F8: press.key = KeyPress::F8; break;
    case VK_F10: press.key = KeyPress::F10; break;
    case VK_F11: press.key = KeyPress::F11; break;
    case VK_ESCAPE: press.key = KeyPress::ESCAPE; break;
    default: return MenuAct::NONE;
    }
    press.repeated = HIWORD(info) & KF_REPEAT;
    press.ctrl = held(VK_CONTROL), press.alt = held(VK_MENU), press.shift = held(VK_SHIFT);
    return menu_act_of(press, menu_takes_text());
}

// The pointer first: the press may be the first the menu hears of the mouse.
static void mouse_button(int which, bool down, LPARAM where) {
    menu_event_mouse_pos((float)GET_X_LPARAM(where), (float)GET_Y_LPARAM(where));
    menu_event_mouse_button(which, down);
}

// 1: the message ends here, with *res as its answer. Keys the menu has used go on to the window all the same, so that
// Windows makes characters of them (WM_CHAR) and its own keys keep working.
extern "C" int menu_window_msg(HWND, UINT msg, WPARAM w, LPARAM l, LRESULT *res) {
    bool taken = false;
    if (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) {
        if (!menu_is_open()) return 0;
        switch (msg) {
        case WM_MOUSEMOVE: menu_event_mouse_pos((float)GET_X_LPARAM(l), (float)GET_Y_LPARAM(l)); break;
        case WM_MOUSEWHEEL: menu_event_wheel(0, (float)GET_WHEEL_DELTA_WPARAM(w) / WHEEL_DELTA); break;
        case WM_LBUTTONDOWN: mouse_button(0, true, l); break;
        case WM_LBUTTONUP: mouse_button(0, false, l); break;
        case WM_RBUTTONDOWN: mouse_button(1, true, l); break;
        case WM_RBUTTONUP: mouse_button(1, false, l); break;
        case WM_MBUTTONDOWN: mouse_button(2, true, l); break;
        case WM_MBUTTONUP: mouse_button(2, false, l); break;
        }
    } else if (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN || msg == WM_KEYUP || msg == WM_SYSKEYUP) {
        const bool down = msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN;
        const MenuAct act = down ? act_of(w, l) : MenuAct::NONE;
        taken = act != MenuAct::NONE;
        if (taken) menu_do(act);
        else if (const int key = menu_takes_text() ? menu_key_of(kKeys, (int)w) : 0) menu_event_key(key, down);
    } else if (msg == WM_CHAR) {   // a character for the search field; below the space are Ctrl's combinations
        taken = menu_takes_text() && w >= ' ' && w != 0x7f;
        if (taken) menu_event_char16((unsigned)w);
    } else if (msg == WM_SETFOCUS || msg == WM_KILLFOCUS) {
        menu_event_focus(msg == WM_SETFOCUS);
    }
    if (taken) *res = 0;
    return taken;
}
