// The menu's input without a window and without Dear ImGui: the inbox between the threads, the stick as a D-pad, the pad's
// presses (ui/menu_inbox.h), and the port's own keys (ui/window_keys.h).
#include "ui/menu_inbox.h"
#include "ui/window_keys.h"

#include <vector>

#include "menu_parts_check.h"

static MenuEvent key(int code, bool on) { return {MenuEvent::KEY, on, code, 0, 0}; }
static MenuEvent move(float x) { return {MenuEvent::MOVE, false, 0, x, x + 1}; }

static void inbox(void) {
    static MenuInbox box;
    CHECK(box.size() == 0);
    // Only the last of several positions in a row counts, but none is dropped across a click.
    box.add(move(1)), box.add(move(2)), box.add({MenuEvent::BUTTON, true, 0, 0, 0}), box.add(move(3)), box.add(move(4));
    CHECK(box.size() == 3);
    CHECK(box.begin()[0].x == 2 && box.begin()[0].y == 3 && box.begin()[1].kind == MenuEvent::BUTTON && box.begin()[2].x == 4);
    box.clear();
    CHECK(box.size() == 0 && box.begin() == box.end());

    // Full of presses: a release, of a key or a button, and the focus still have room.
    int presses = 0;
    while (box.add(key(presses, true))) presses++;
    CHECK(presses == MenuInbox::ROOM - MenuInbox::KEPT_BACK);
    CHECK(!box.add({MenuEvent::WHEEL, false, 0, 0, 1}) && !box.add({MenuEvent::BUTTON, true, 0, 0, 0}) && !box.add(move(1)));
    CHECK(box.add(key(5, false)) && box.add({MenuEvent::BUTTON, false, 0, 0, 0}) && box.add({MenuEvent::FOCUS, true, 0, 0, 0}));
    CHECK(box.end()[-3].code == 5 && !box.end()[-3].on);
    int more = 0;
    while (box.add(key(1, false))) more++;
    CHECK(more == MenuInbox::KEPT_BACK - 3 && box.size() == MenuInbox::ROOM);
    int at = 0;   // in the order they came
    for (const MenuEvent &e : box) {
        if (at < presses) CHECK(e.code == at && e.on);
        at++;
    }
}

static void stick(void) {
    enum { UP = 10, DOWN, LEFT, RIGHT, NONE = StickDpad::NONE };
    const int full = 32767;
    StickDpad s(UP, DOWN, LEFT, RIGHT);
    CHECK(s.follow(0, 0) == NONE);
    CHECK(s.follow(0, full) == UP && s.follow(0, 0) == NONE);
    CHECK(s.follow(0, -full) == DOWN && s.follow(0, 0) == NONE);
    CHECK(s.follow(-full, 0) == LEFT && s.follow(0, 0) == NONE);
    CHECK(s.follow(full, 0) == RIGHT && s.follow(0, 0) == NONE);
    CHECK(s.follow(full * 49 / 100, 0) == NONE && s.follow(full * 51 / 100, 0) == RIGHT);
    CHECK(s.follow(full * 36 / 100, 0) == RIGHT);          // kept below the start
    CHECK(s.follow(full * 36 / 100, full) == RIGHT);       // and against a stronger push another way
    CHECK(s.follow(full * 34 / 100, full) == UP);          // let go: the other way takes over at once
    CHECK(s.follow(0, full * 34 / 100) == NONE);
    CHECK(s.follow(full * 6 / 10, full * 7 / 10) == UP && s.follow(0, 0) == NONE);
    CHECK(s.follow(full * 7 / 10, full * 6 / 10) == RIGHT && s.follow(0, 0) == NONE);
    CHECK(s.follow(-full, -full) == DOWN);                 // an exact diagonal: up or down
}

static void edges(void) {
    PadEdges e;
    std::vector<int> seen;
    const auto note = [&](int button, bool down) { seen.push_back(down ? button : -button); };
    e.start_from(1u << 3);
    e.look(1u << 3, note);
    CHECK(seen.empty());
    e.look(1u << 3 | 1u << 5 | 1ull << 40, note);
    CHECK(seen == std::vector<int>{5, 40});
    seen.clear();
    e.look(1u << 7, note);
    CHECK(seen == std::vector<int>{-3, -5, 7, -40});
    seen.clear();
    e.look(1u << 7, note);
    CHECK(seen.empty());
}

static MenuAct act(KeyPress::Key k, const char *with = "", bool menu_reads = false, bool repeated = false) {
    KeyPress p = {k, repeated, false, false, false};
    for (; *with; with++) (*with == 'c' ? p.ctrl : *with == 'a' ? p.alt : p.shift) = true;
    return menu_act_of(p, menu_reads);
}

static void port_keys(void) {
    CHECK(act(KeyPress::F1) == MenuAct::TOGGLE && act(KeyPress::F1, "cas", true) == MenuAct::TOGGLE);
    CHECK(act(KeyPress::ESCAPE) == MenuAct::TOGGLE);
    CHECK(act(KeyPress::ESCAPE, "", true) == MenuAct::NONE);   // for the menu, which closes what is open first
    CHECK(act(KeyPress::F1, "", false, true) == MenuAct::NONE && act(KeyPress::ESCAPE, "", false, true) == MenuAct::NONE);
    CHECK(act(KeyPress::F10) == MenuAct::NEXT_OVERLAY && act(KeyPress::F10, "s") == MenuAct::NEXT_PROFILE_VIEW);
    CHECK(act(KeyPress::F10, "c") == MenuAct::PIN_PROFILE && act(KeyPress::F10, "cs") == MenuAct::PIN_PROFILE);
    CHECK(act(KeyPress::F10, "a") == MenuAct::SAVE_PROFILE && act(KeyPress::F10, "acs") == MenuAct::SAVE_PROFILE);
    CHECK(act(KeyPress::F10, "c", true, true) == MenuAct::SWALLOW);   // held: nothing more, and not to the window either
    CHECK(act(KeyPress::F11, "c") == MenuAct::BENCHMARK && act(KeyPress::F8, "c") == MenuAct::REPORT);
    CHECK(act(KeyPress::F11, "c", false, true) == MenuAct::SWALLOW && act(KeyPress::F8, "c", false, true) == MenuAct::SWALLOW);
    for (const char *with : {"", "a", "s", "ca", "cs", "cas"}) {   // these belong to the window and to the flight recorder
        CHECK(act(KeyPress::F11, with) == MenuAct::NONE);
        CHECK(act(KeyPress::F8, with) == MenuAct::NONE);
    }
    CHECK(act(KeyPress::OTHER, "c") == MenuAct::NONE);

    static const KeyRun runs[] = {{65, 26, 500}, {48, 10, 700}, {13, 1, 900}};
    CHECK(menu_key_of(runs, 65) == 500 && menu_key_of(runs, 90) == 525 && menu_key_of(runs, 91) == 0 && menu_key_of(runs, 64) == 0);
    CHECK(menu_key_of(runs, 48) == 700 && menu_key_of(runs, 57) == 709 && menu_key_of(runs, 13) == 900 && menu_key_of(runs, 14) == 0);
}

int main(void) {
    inbox();
    stick();
    edges();
    port_keys();
    return checked();
}
