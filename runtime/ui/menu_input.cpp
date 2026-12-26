// The menu's open state and its input (menu_input.h). The parts without a window or ImGui are in menu_inbox.h.
#include "ui/menu_input.h"

#include <atomic>

#include "ui/menu_inbox.h"

extern "C" {
#include "coop_chat.h"
#include "input.h"
#include "input_map.h"
#include "platform/platform.h"
#include "ui/menu.h"
void rt_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));   // host.h, which is C only
}

namespace {

struct Guard {
    explicit Guard(PlatMutex &m) : m(m) { plat_mutex_lock(&m); }
    ~Guard() { plat_mutex_unlock(&m); }
    Guard(const Guard &) = delete;
    PlatMutex &m;
};

std::atomic<bool> is_open, changed, gave_up;
PlatMutex inbox_lock = PLAT_MUTEX_INIT;
MenuInbox inbox;

// The window thread (F1, Esc), the thread that reads the pad (Minus and Plus) and the present path (Continue, B) can all
// decide at once. The state, the game's input block and the log line follow one decision at a time.
template <class Decide> void decide_open(Decide decide) {
    static PlatMutex lock = PLAT_MUTEX_INIT;
    Guard one_at_a_time(lock);
    const bool before = is_open, now = decide(before);
    if (now == before) return;
    if (now) menu_input_drop();   // what arrived after the last picture of the time before belongs to that time
    is_open = now;
    changed = true;
    input_menu(now);
    rt_log("menu: %s", now ? "open" : "closed");
}

void arrived(const MenuEvent &e) {
    if (!menu_is_open() && coop_chat_typing() < 2) return;   // 2: a chat message is typed over the game
    Guard hold(inbox_lock);
    inbox.add(e);
}

void hand_over(ImGuiIO &io, const MenuEvent &e) {
    switch (e.kind) {
    case MenuEvent::KEY:
        io.AddKeyEvent((ImGuiKey)e.code, e.on);
        // ImGui reads Ctrl and Shift as modifiers (Ctrl+F, Ctrl+Up on a mod row) from keys of their own
        if (e.code == ImGuiKey_LeftCtrl) io.AddKeyEvent(ImGuiMod_Ctrl, e.on);
        if (e.code == ImGuiKey_LeftShift) io.AddKeyEvent(ImGuiMod_Shift, e.on);
        return;
    case MenuEvent::MOVE: return io.AddMousePosEvent(e.x, e.y);
    case MenuEvent::BUTTON: return io.AddMouseButtonEvent(e.code, e.on);
    case MenuEvent::WHEEL: return io.AddMouseWheelEvent(e.x, e.y);
    case MenuEvent::FOCUS: return io.AddFocusEvent(e.on);
    case MenuEvent::CODEPOINT: return io.AddInputCharacter((unsigned)e.code);
    case MenuEvent::UTF16: return io.AddInputCharacterUTF16((ImWchar16)e.code);
    }
}

// The ImGui key of a Switch button, by where the button sits on a Nintendo pad: ImGui confirms with the lower face button
// and goes back with the right one, which here are A and B. None: a button the menu does not use.
ImGuiKey pad_key(int button) {
    switch (button) {
    case B_A: return ImGuiKey_GamepadFaceDown;
    case B_B: return ImGuiKey_GamepadFaceRight;
    case B_X: return ImGuiKey_GamepadFaceUp;
    case B_Y: return ImGuiKey_GamepadFaceLeft;
    case B_UP: return ImGuiKey_GamepadDpadUp;
    case B_DOWN: return ImGuiKey_GamepadDpadDown;
    case B_LEFT: return ImGuiKey_GamepadDpadLeft;
    case B_RIGHT: return ImGuiKey_GamepadDpadRight;
    case B_L: return ImGuiKey_GamepadL1;
    case B_R: return ImGuiKey_GamepadR1;
    case B_ZL: return ImGuiKey_GamepadL2;
    case B_ZR: return ImGuiKey_GamepadR2;
    case B_STICK_R: return ImGuiKey_GamepadR3;
    default: return ImGuiKey_None;
    }
}

}   // namespace

extern "C" int menu_is_open(void) { return is_open.load(std::memory_order_relaxed); }
extern "C" int menu_takes_text(void) { return menu_is_open() || coop_chat_typing(); }
extern "C" void menu_toggle(void) {
    if (!menu_gave_up()) decide_open([](bool open) { return !open; });
}

void menu_set_open(bool open) {
    decide_open([open](bool) { return open; });
}
void menu_give_up(void) {
    gave_up = true;
    menu_set_open(false);
}
bool menu_gave_up(void) { return gave_up.load(std::memory_order_relaxed); }
bool menu_open_changed(void) { return changed.exchange(false); }

extern "C" void menu_event_key(int key, int down) { arrived({MenuEvent::KEY, down != 0, key, 0, 0}); }
extern "C" void menu_event_mouse_pos(float x, float y) { arrived({MenuEvent::MOVE, false, 0, x, y}); }
extern "C" void menu_event_mouse_button(int button, int down) { arrived({MenuEvent::BUTTON, down != 0, button, 0, 0}); }
extern "C" void menu_event_wheel(float dx, float dy) { arrived({MenuEvent::WHEEL, false, 0, dx, dy}); }
extern "C" void menu_event_focus(int focused) { arrived({MenuEvent::FOCUS, focused != 0, 0, 0, 0}); }
extern "C" void menu_event_char(unsigned codepoint) { arrived({MenuEvent::CODEPOINT, false, (int)codepoint, 0, 0}); }
extern "C" void menu_event_char16(unsigned unit) { arrived({MenuEvent::UTF16, false, (int)unit, 0, 0}); }

void menu_do(MenuAct act) {
    switch (act) {
    case MenuAct::TOGGLE: return menu_toggle();
    case MenuAct::NEXT_OVERLAY: return menu_perf_cycle();
    case MenuAct::NEXT_PROFILE_VIEW: return menu_prof_cycle_view();
    case MenuAct::PIN_PROFILE: return menu_prof_pin_baseline();
    case MenuAct::SAVE_PROFILE: return menu_prof_export_csv();
    case MenuAct::BENCHMARK: return menu_bench_toggle();
    case MenuAct::REPORT: return menu_problem_report();
    case MenuAct::NONE:
    case MenuAct::SWALLOW: return;
    }
}

void menu_input_drop(void) {
    Guard hold(inbox_lock);
    inbox.clear();
}

void menu_input_feed(ImGuiIO &io) {
    static MenuInbox now;   // the present path only; the window thread waits for the copy, not for ImGui
    {
        Guard hold(inbox_lock);
        now = inbox;
        inbox.clear();
    }
    for (const MenuEvent &e : now) hand_over(io, e);
}

// The left stick moves the cursor as the D-pad does; ImGui by itself only scrolls the page with it. ImGui repeats a held
// direction.
void menu_input_feed_pad(ImGuiIO &io, bool fresh) {
    static StickDpad stick(B_UP, B_DOWN, B_LEFT, B_RIGHT);
    static PadEdges edges;
    uint64_t held = 0;
    int32_t x = 0, y = 0;
    if (input_pad_read(&held, &x, &y)) io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
    else io.BackendFlags &= ~ImGuiBackendFlags_HasGamepad;
    if (const int dir = stick.follow(x, y); dir != StickDpad::NONE) held |= 1ull << dir;
    if (fresh) return edges.start_from(held);
    edges.look(held, [&](int button, bool down) {
        if (const ImGuiKey key = pad_key(button); key != ImGuiKey_None) io.AddKeyEvent(key, down);
    });
}
