// How often something happens a second, for the performance overlay: measured over half a second at a time, so that the
// number can be read. Without Dear ImGui (tests/menu_perf_test.cpp).
#pragma once
#include <stdint.h>

class RateMeter {
public:
    static constexpr uint64_t WINDOW_NS = 500000000, STALL_NS = 2000000000;

    // count: how many there were up to now, from any start. True when a window ended: rate() is new then.
    bool look(uint64_t now, uint64_t count) {
        const uint64_t passed = now - since_;
        if (!running_ || passed > STALL_NS) {   // a loading screen says nothing about the frame rate
            begin(now, count);
            return false;
        }
        if (passed < WINDOW_NS) return false;
        rate_ = (double)(count - from_) * 1e9 / (double)passed;
        begin(now, count);
        return true;
    }
    double rate() const { return rate_; }   // 0 before the first window has ended
    void stop() { *this = RateMeter(); }

private:
    void begin(uint64_t now, uint64_t count) { running_ = true, since_ = now, from_ = count; }
    bool running_ = false;
    uint64_t since_ = 0, from_ = 0;
    double rate_ = 0;
};
