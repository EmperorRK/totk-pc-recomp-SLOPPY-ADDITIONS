// The frame rate of the performance overlay (ui/rate_meter.h).
#include "ui/rate_meter.h"

#include "menu_parts_check.h"

int main(void) {
    const uint64_t ms = 1000000;
    RateMeter m;
    CHECK(m.rate() == 0 && !m.look(1000 * ms, 500) && m.rate() == 0);   // what was counted before is not the rate
    CHECK(!m.look(1499 * ms, 530) && m.rate() == 0);
    CHECK(m.look(1500 * ms, 530) && m.rate() == 60);
    CHECK(!m.look(1700 * ms, 900) && m.rate() == 60);                   // stands still within the window
    CHECK(m.look(2100 * ms, 554) && m.rate() == 40);                    // 24 in 600 ms
    CHECK(m.look(4100 * ms, 554) && m.rate() == 0);                     // just short of a stall
    CHECK(m.look(4600 * ms, 604) && m.rate() == 100);
    CHECK(!m.look(6601 * ms, 605) && m.rate() == 100);                  // a stall: the last number stays
    CHECK(m.look(7101 * ms, 630) && m.rate() == 50);
    m.stop();
    CHECK(m.rate() == 0 && !m.look(7200 * ms, 700) && m.look(7700 * ms, 710) && m.rate() == 20);
    return checked();
}
