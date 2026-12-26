// The time a remapping cell waits for its press, without a window or a device: binds_page.cpp shows it,
// tests/menu_choices_test.cpp checks it. Times are plat_now_ns values.
#pragma once
#include <stdint.h>

class PressWait {
public:
    static constexpr uint64_t SECOND = 1000000000ull, PATIENCE = 5 * SECOND;
    // How long the window stays once the wait has ended. The press reaches the menu a picture or two after the devices
    // show it. The window must still be there to swallow it: on the page behind, the same press would start the next
    // wait, choose "Continue" or, as Esc, close the menu.
    static constexpr uint64_t LINGER = 350000000ull;

    void begin(uint64_t now) { phase_ = FRESH, since_ = now; }
    void leave() { phase_ = IDLE; }
    bool shown() const { return phase_ != IDLE; }
    bool listening() const { return phase_ == FRESH || phase_ == LISTENING; }
    // True for the first look at the devices, which only notes what is held already.
    bool first_look() {
        const bool first = phase_ == FRESH;
        if (first) phase_ = LISTENING;
        return first;
    }
    // After each look: answered when it brought an end (the press, or Esc). Patience ends it too.
    void looked(uint64_t now, bool answered) {
        if (listening() && (answered || now - since_ > PATIENCE)) phase_ = ENDED, ended_ = now;
    }
    // For the countdown, which never shows 0.
    int seconds_left(uint64_t now) const {
        const uint64_t waited = (now - since_) / SECOND, all = PATIENCE / SECOND;
        return waited < all ? (int)(all - waited) : 1;
    }
    bool may_leave(uint64_t now) const { return phase_ == ENDED && now - ended_ > LINGER; }

private:
    enum { IDLE, FRESH, LISTENING, ENDED } phase_ = IDLE;
    uint64_t since_ = 0, ended_ = 0;
};
