// The lists of the menu's choice rows (ui/choices.h) and the time a binding waits for its press (ui/press_wait.h).
#include "ui/choices.h"
#include "ui/press_wait.h"

#include <string.h>

#include "menu_parts_check.h"

static std::string sizes(const PixelSize *monitor, const PixelSize *in_use) {
    std::string out;
    for (const PixelSize &s : window_sizes(monitor, in_use)) out += s.text("x") + " ";
    return out;
}

static void lists(void) {
    Choices c;
    CHECK(c.count() == 0 && c.find("") == -1);
    c.add("", "Automatic");
    c.add({"1", "2"});
    for (int i = 0; i < 100; i++) c.add("v" + std::to_string(i), "name " + std::to_string(i));   // the first ones must not move
    CHECK(c.count() == 103 && !strcmp(c.values()[0], "") && !strcmp(c.names()[0], "Automatic"));
    CHECK(!strcmp(c.values()[2], "2") && !strcmp(c.names()[2], "2") && !strcmp(c.names()[102], "name 99"));
    CHECK(c.find("") == 0 && c.find("v7") == 10 && c.find("name 7") == -1);
}

static void pixel_sizes(void) {
    PixelSize s;
    CHECK(PixelSize::read("2560x1080", s) && s.w == 2560 && s.h == 1080);
    CHECK(!PixelSize::read("2560", s) && !PixelSize::read("", s) && !PixelSize::read("auto", s));
    CHECK((PixelSize{1920, 1080}.fits({1920, 1080})) && !(PixelSize{1920, 1081}.fits({1920, 1080})) && !(PixelSize{1921, 1}.fits({1920, 1080})));
    CHECK((PixelSize{65536, 65536}.area()) == 4294967296ll);
    Choices c;
    PixelSize{1280, 720}.add_to(c);
    SAME(c.values()[0], "1280x720");
    SAME(c.names()[0], "1280 \u00d7 720");

    SAME(sizes(nullptr, nullptr), "1280x720 1366x768 1600x900 1920x1080 2560x1440 3200x1800 3840x2160 ");
    const PixelSize full{1920, 1080}, small{1366, 768}, wide{3440, 1440}, own{1700, 900}, huge{5000, 3000}, usual{2560, 1440};
    SAME(sizes(&full, nullptr), "1280x720 1366x768 1600x900 1920x1080 ");
    SAME(sizes(&small, nullptr), "1280x720 1366x768 1920x1080 ");                           // the default stays
    SAME(sizes(&wide, nullptr), "1280x720 1366x768 1600x900 1920x1080 2560x1440 ");
    SAME(sizes(&full, &own), "1280x720 1366x768 1600x900 1700x900 1920x1080 ");             // in its place by area
    SAME(sizes(&full, &usual), "1280x720 1366x768 1600x900 1920x1080 2560x1440 ");          // in use though it does not fit
    SAME(sizes(&full, &huge), "1280x720 1366x768 1600x900 1920x1080 5000x3000 ");
    SAME(sizes(nullptr, &full), sizes(nullptr, nullptr));                                    // once only
}

static std::string caps(unsigned w, unsigned h) {
    std::string out;
    for (const std::string &c : hud_width_caps(w, h)) out += c + " ";
    return out;
}

static void waiting(void) {
    const uint64_t second = PressWait::SECOND, t0 = 77;
    PressWait w;
    CHECK(!w.shown() && !w.listening() && !w.may_leave(~0ull));
    w.begin(t0);
    CHECK(w.shown() && w.listening());
    CHECK(w.first_look() && !w.first_look() && w.listening());
    CHECK(w.seconds_left(t0) == 5 && w.seconds_left(t0 + second - 1) == 5 && w.seconds_left(t0 + second) == 4);
    CHECK(w.seconds_left(t0 + 5 * second) == 1 && w.seconds_left(t0 + 60 * second) == 1);
    w.looked(t0 + second, false);
    CHECK(w.listening() && !w.may_leave(t0 + 4 * second));
    // The press: nothing more is taken, and the window stays a little so that the menu does not get the same press.
    w.looked(t0 + 2 * second, true);
    CHECK(w.shown() && !w.listening());
    w.looked(t0 + 2 * second + 1000, true);   // too late to count
    CHECK(!w.may_leave(t0 + 2 * second + PressWait::LINGER) && w.may_leave(t0 + 2 * second + PressWait::LINGER + 1));
    w.leave();
    CHECK(!w.shown());
    // Nobody presses anything
    w.begin(t0);
    CHECK(w.first_look());
    w.looked(t0 + 5 * second, false);
    CHECK(w.listening());
    w.looked(t0 + 5 * second + 1, false);
    CHECK(!w.listening() && w.shown());
}

int main(void) {
    lists();
    pixel_sizes();
    SAME(caps(1920, 1080), "");
    SAME(caps(1280, 800), "");
    SAME(caps(2100, 900), "16:9 ");     // 21:9 itself
    SAME(caps(1795, 1000), "");         // within 1 % of 16:9
    SAME(caps(1800, 1000), "16:9 ");
    SAME(caps(3440, 1440), "21:9 16:9 ");
    SAME(caps(3840, 1080), "21:9 16:9 ");
    SAME(caps(1920, 0), "");
    waiting();
    return checked();
}
