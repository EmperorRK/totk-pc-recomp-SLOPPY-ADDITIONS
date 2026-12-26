// The menu's ears on a Windows window (ui/menu_win.cpp): which messages reach the menu, which end there, which keys do what.
// No window is opened; the keys held are made up. Windows only.
#include <windows.h>
static bool g_ctrl, g_alt, g_shift;
static SHORT held_key(int vk) { return (vk == VK_CONTROL ? g_ctrl : vk == VK_MENU ? g_alt : vk == VK_SHIFT && g_shift) ? (SHORT)0x8000 : 1; }
#define GetKeyState held_key
#include "ui/menu_win.cpp"

#include "menu_parts_check.h"

static bool g_open, g_typing;
static std::string g_heard;
template <class... V> static void hear(const char *f, V... v) { char s[64]; snprintf(s, sizeof s, f, v...); g_heard += s; }

extern "C" {
int menu_is_open(void) { return g_open; }
int menu_takes_text(void) { return g_open || g_typing; }
void menu_event_key(int key, int down) { hear("%s%s ", down ? "+" : "-", ImGui::GetKeyName((ImGuiKey)key)); }
void menu_event_mouse_pos(float x, float y) { hear("at %g,%g ", x, y); }
void menu_event_mouse_button(int button, int down) { hear("%cbutton%d ", down ? '+' : '-', button); }
void menu_event_wheel(float x, float y) { hear("wheel %g,%g ", x, y); }
void menu_event_focus(int on) { hear("focus%d ", on); }
void menu_event_char16(unsigned c) { hear("char%x ", c); }
}
void menu_do(MenuAct act) { hear("act%d ", (int)act); }
const char *ImGui::GetKeyName(ImGuiKey key) {   // ImGui itself is not linked
    static const char *const words[] = {"Tab", "Left", "Right", "Up", "Down", "PageUp", "PageDown", "Home", "End", "Insert", "Delete", "Backspace", "Space", "Enter", "Escape"};
    static char one[16];
    if (key >= ImGuiKey_Tab && key <= ImGuiKey_Escape) return words[key - ImGuiKey_Tab];
    if (key >= ImGuiKey_A && key <= ImGuiKey_Z) snprintf(one, sizeof one, "%c", 'a' + (key - ImGuiKey_A));
    else if (key >= ImGuiKey_0 && key <= ImGuiKey_9) snprintf(one, sizeof one, "%d", key - ImGuiKey_0);
    else if (key >= ImGuiKey_Keypad0 && key <= ImGuiKey_Keypad9) snprintf(one, sizeof one, "pad%d", key - ImGuiKey_Keypad0);
    else return key == ImGuiKey_LeftCtrl ? "Ctrl" : key == ImGuiKey_LeftShift ? "Shift" : key == ImGuiKey_Minus ? "minus" : key == ImGuiKey_Period ? "period" : key == ImGuiKey_Apostrophe ? "'" : key == ImGuiKey_KeypadDecimal ? "pad." : key == ImGuiKey_KeypadSubtract ? "pad-" : key == ImGuiKey_KeypadMultiply ? "pad*" : "?";
    return one;
}

// What the menu heard of a message, with a "!" when the message ended there (and was answered with 0).
static std::string send(UINT msg, WPARAM w = 0, LPARAM l = 0) {
    LRESULT answer = 99;
    g_heard.clear();
    const int ended = menu_window_msg(nullptr, msg, w, l, &answer);
    CHECK(answer == (ended ? 0 : 99));
    return g_heard + (ended ? "!" : "");
}
static const LPARAM REPEAT = 1 << 30;

int main(void) {
    const std::string toggle = "act" + std::to_string((int)MenuAct::TOGGLE) + " !", overlay = "act" + std::to_string((int)MenuAct::NEXT_OVERLAY) + " !";
    // Closed: only the port's keys and the focus
    SAME(send(WM_KEYDOWN, VK_F1), toggle);
    SAME(send(WM_KEYDOWN, VK_F1, REPEAT), "");
    SAME(send(WM_KEYDOWN, VK_ESCAPE), toggle);
    SAME(send(WM_KEYUP, VK_F1), "");
    SAME(send(WM_SYSKEYDOWN, VK_F10), overlay);
    SAME(send(WM_SYSKEYDOWN, VK_F10, REPEAT), "act" + std::to_string((int)MenuAct::SWALLOW) + " !");
    g_alt = true;
    SAME(send(WM_SYSKEYDOWN, VK_F10), "act" + std::to_string((int)MenuAct::SAVE_PROFILE) + " !");
    g_alt = false, g_ctrl = true;
    SAME(send(WM_KEYDOWN, VK_F11), "act" + std::to_string((int)MenuAct::BENCHMARK) + " !");
    SAME(send(WM_KEYDOWN, VK_F8), "act" + std::to_string((int)MenuAct::REPORT) + " !");
    g_shift = true;
    SAME(send(WM_KEYDOWN, VK_F8), "");
    g_shift = g_ctrl = false;
    SAME(send(WM_KEYDOWN, VK_F11), "");
    SAME(send(WM_KEYDOWN, 'A') + send(WM_CHAR, 'a') + send(WM_MOUSEMOVE) + send(WM_LBUTTONDOWN) + send(WM_MOUSEWHEEL, 120 << 16), "");
    SAME(send(WM_SETFOCUS) + send(WM_KILLFOCUS), "focus1 focus0 ");
    SAME(send(WM_PAINT) + send(WM_SIZE), "");

    // A chat message is typed with the menu closed: keys and characters, but not the mouse
    g_typing = true;
    SAME(send(WM_KEYDOWN, 'A') + send(WM_CHAR, 'a') + send(WM_MOUSEMOVE), "+a char61 !");
    SAME(send(WM_KEYDOWN, VK_ESCAPE), "+Escape ");
    g_typing = false;

    g_open = true;
    SAME(send(WM_KEYDOWN, VK_ESCAPE), "+Escape ");
    SAME(send(WM_KEYDOWN, VK_F1), toggle);
    SAME(send(WM_KEYDOWN, 'Q') + send(WM_KEYDOWN, 'Q', REPEAT) + send(WM_KEYUP, 'Q') + send(WM_SYSKEYUP, 'Z'), "+q +q -q -z ");
    std::string keys;
    for (int vk : {VK_TAB, VK_LEFT, VK_RIGHT, VK_UP, VK_DOWN, VK_PRIOR, VK_NEXT, VK_HOME, VK_END, VK_DELETE, VK_BACK, VK_SPACE, VK_RETURN,
                   VK_CONTROL, VK_SHIFT, (int)'0', (int)'9', VK_NUMPAD0, VK_NUMPAD9, VK_OEM_MINUS, VK_OEM_PERIOD, VK_OEM_7, VK_DECIMAL, VK_SUBTRACT, VK_MULTIPLY})
        keys += send(WM_KEYDOWN, vk);
    SAME(keys, "+Tab +Left +Right +Up +Down +PageUp +PageDown +Home +End +Delete +Backspace +Space +Enter +Ctrl +Shift +0 +9 +pad0 +pad9 "
               "+minus +period +' +pad. +pad- +pad* ");
    SAME(send(WM_KEYDOWN, VK_INSERT) + send(WM_KEYDOWN, VK_F5) + send(WM_KEYDOWN, VK_LWIN), "");

    SAME(send(WM_CHAR, 0x1f) + send(WM_CHAR, 0x7f) + send(WM_CHAR, 3), "");
    SAME(send(WM_CHAR, ' ') + send(WM_CHAR, 0xD83D), "char20 !chard83d !");
    const LPARAM where = MAKELPARAM(300, (WORD)-20);   // dragged out at the top
    SAME(send(WM_MOUSEMOVE, 0, where), "at 300,-20 ");
    SAME(send(WM_LBUTTONDOWN, 0, where) + send(WM_LBUTTONUP), "at 300,-20 +button0 at 0,0 -button0 ");
    SAME(send(WM_RBUTTONDOWN) + send(WM_RBUTTONUP), "at 0,0 +button1 at 0,0 -button1 ");
    SAME(send(WM_MBUTTONDOWN) + send(WM_MBUTTONUP), "at 0,0 +button2 at 0,0 -button2 ");
    SAME(send(WM_XBUTTONDOWN) + send(WM_MOUSEHWHEEL, 120 << 16), "");
    SAME(send(WM_MOUSEWHEEL, (WPARAM)(WORD)-60 << 16, where), "wheel 0,-0.5 ");
    return checked();
}
