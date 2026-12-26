// The parts of the menu's input that need neither a window nor Dear ImGui: the inbox between the window thread and the
// present path, and what turns a gamepad's state into presses. menu_input.cpp uses them, tests/menu_input_test.cpp
// checks them alone.
#pragma once
#include <stddef.h>
#include <stdint.h>

struct MenuEvent {
    enum Kind : uint8_t { KEY, MOVE, BUTTON, WHEEL, FOCUS, CODEPOINT, UTF16 };
    Kind kind;
    bool on;       // KEY and BUTTON: pressed; FOCUS: gained
    int code;      // KEY: the ImGuiKey; BUTTON: which one; CODEPOINT and UTF16: the character
    float x, y;    // MOVE: the position; WHEEL: the distance
};

// Events in the order they came. The menu empties it once per picture, so it only fills up while no picture is shown (a
// long load with the menu open). What is lost then matters: a release that never arrives leaves a key or a button held,
// so the last places are kept for releases and for the focus.
class MenuInbox {
public:
    enum { ROOM = 256, KEPT_BACK = 64 };

    bool add(const MenuEvent &e) {
        if (e.kind == MenuEvent::MOVE && count_ && events_[count_ - 1].kind == MenuEvent::MOVE) {
            events_[count_ - 1] = e;   // nobody saw the position before: the pointer is only where it is now
            return true;
        }
        const bool ends_something = ((e.kind == MenuEvent::KEY || e.kind == MenuEvent::BUTTON) && !e.on) || e.kind == MenuEvent::FOCUS;
        if (count_ >= (ends_something ? ROOM : ROOM - KEPT_BACK)) return false;
        events_[count_++] = e;
        return true;
    }
    void clear() { count_ = 0; }
    size_t size() const { return count_; }
    const MenuEvent *begin() const { return events_; }
    const MenuEvent *end() const { return events_ + count_; }

private:
    MenuEvent events_[ROOM];
    size_t count_ = 0;
};

// The left stick as a D-pad. A direction starts when the stick is pushed at least START of the way along it and stays
// until the push along that same direction is down to KEEP, so a stick held near the diagonal does not flicker between
// two directions. up, down, left and right are the caller's own numbers for them; NONE is no direction.
class StickDpad {
public:
    enum { NONE = -1 };
    static constexpr float START = 0.5f, KEEP = 0.35f;

    StickDpad(int up, int down, int left, int right) : arms_{{up, 0, 1}, {down, 0, -1}, {right, 1, 0}, {left, -1, 0}} {}

    // x and y are -32767..32767, y positive upwards. The direction held now.
    int follow(int32_t x, int32_t y) {
        const float px = (float)x / 32767.0f, py = (float)y / 32767.0f;
        if (held_ && held_->push(px, py) > KEEP) return held_->id;
        held_ = nullptr;
        float most = 0;
        for (const Arm &a : arms_) {
            const float p = a.push(px, py);
            if (p >= START && p > most) most = p, held_ = &a;   // equal pushes: the vertical arm, listed first
        }
        return held_ ? held_->id : (int)NONE;
    }

private:
    struct Arm {
        int id, dx, dy;
        float push(float x, float y) const { return x * (float)dx + y * (float)dy; }
    };
    const Arm arms_[4];
    const Arm *held_ = nullptr;
};

// Which buttons of a pad went down or up since the last look.
class PadEdges {
public:
    // A button held at this moment is not a press: it has to be let go first.
    void start_from(uint64_t held) { last_ = held; }
    template <class Changed> void look(uint64_t held, Changed changed) {
        for (uint64_t left = held ^ last_; left; left &= left - 1) {
            const int bit = __builtin_ctzll(left);
            changed(bit, (held >> bit & 1) != 0);
        }
        last_ = held;
    }

private:
    uint64_t last_ = 0;
};
