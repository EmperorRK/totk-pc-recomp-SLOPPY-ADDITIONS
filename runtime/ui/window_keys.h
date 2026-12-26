// What the two window adapters (menu_win.cpp, menu_sdl.cpp) have in common: the keys that work whether or not the menu is
// open, and the look-up of a window system's key codes. Neither a window system nor Dear ImGui is needed here;
// tests/menu_input_test.cpp checks it alone.
#pragma once
#include <stddef.h>

struct KeyPress {
    enum Key { OTHER, F1, F8, F10, F11, ESCAPE } key;
    bool repeated;   // the key was down already
    bool ctrl, alt, shift;
};

enum class MenuAct {
    NONE,      // not a key of the port: the menu or the game may use it
    SWALLOW,   // one of the port's, but there is nothing to do: nobody else gets it either
    TOGGLE, NEXT_OVERLAY, NEXT_PROFILE_VIEW, PIN_PROFILE, SAVE_PROFILE, BENCHMARK, REPORT
};

// menu_reads: the menu takes the keyboard, so Esc is for it. It closes itself, one level at a time.
inline MenuAct menu_act_of(const KeyPress &k, bool menu_reads) {
    const bool only_ctrl = k.ctrl && !k.alt && !k.shift;
    MenuAct act = MenuAct::NONE;
    switch (k.key) {
    case KeyPress::OTHER: return act;
    case KeyPress::ESCAPE:
    case KeyPress::F1:   // held down, both are left to whoever comes next
        return k.repeated || (k.key == KeyPress::ESCAPE && menu_reads) ? act : MenuAct::TOGGLE;
    case KeyPress::F10:   // never passed on: Windows would open the window's own menu
        act = k.alt ? MenuAct::SAVE_PROFILE : k.ctrl ? MenuAct::PIN_PROFILE : k.shift ? MenuAct::NEXT_PROFILE_VIEW
            : MenuAct::NEXT_OVERLAY;
        break;
    case KeyPress::F11: if (only_ctrl) act = MenuAct::BENCHMARK; break;
    case KeyPress::F8: if (only_ctrl) act = MenuAct::REPORT; break;
    }
    return act != MenuAct::NONE && k.repeated ? MenuAct::SWALLOW : act;
}

// A run of key codes that lie side by side in the window system and in Dear ImGui alike: code .. code + count - 1 are the
// ImGuiKeys from key on.
struct KeyRun {
    int code, count, key;
};
template <size_t N> int menu_key_of(const KeyRun (&runs)[N], int code) {   // 0, ImGuiKey_None, for a key the menu has no use for
    for (const KeyRun &r : runs)
        if (code >= r.code && code < r.code + r.count) return r.key + (code - r.code);
    return 0;
}
