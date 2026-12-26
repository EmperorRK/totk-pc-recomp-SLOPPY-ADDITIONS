// The menu's test script: settings that open the menu and work it without a hand on the PC, for screenshots and tests.
//
// TOTK_MENU_TEST=<picture>[:<pictures per page>]: the menu opens at that presented picture and shows each of its pages for
// that many pictures (default 30). The last picture of a page is saved in TOTK_MENU_TEST_DIR (default: the working folder)
// as menu-test-<picture>-<page>.png. After the last page the menu closes.
// TOTK_MENU_TEST_SET=<picture>:<key>=<value>[,<key>=<value>...][;<picture>:...]: settings that change at a picture, menu
// open or not. A key may leave out its TOTK_. Groups are in the order of their pictures: a later group never overtakes
// an earlier one.
//
// This file only reads the two; it needs neither the menu nor the game (tests/menu_script_test.cpp). What a key does is
// test_apply_sets in ui/menu.cpp.
#pragma once
#include <stdint.h>

#include <algorithm>
#include <charconv>
#include <string>
#include <string_view>
#include <vector>

struct TestSet { uint64_t frame; std::string key_text, value_text; const char *key, *value; };

class MenuScript {
public:
    enum { PAGE_FRAMES = 30 };

    uint64_t at = 0;                  // the picture the menu opens at, 0: it does not
    uint64_t per_page = PAGE_FRAMES;
    uint64_t opened = 0;              // the picture it was opened at, 0 not yet
    int page = -1;                    // the page being shown, -1 none

    // open: TOTK_MENU_TEST, changes: TOTK_MENU_TEST_SET; either may be null.
    void read(const char *open, const char *changes) {
        if (open) read_open(open);
        if (changes) read_changes(changes);
    }
    size_t changes() const { return changes_.size(); }
    bool due(uint64_t frame) const { return next_ < changes_.size() && changes_[next_].frame <= frame; }
    // The next change; only after due said so. It stays where it is until the script is read again.
    const TestSet &take() {
        TestSet &c = changes_[next_++];
        c.key = c.key_text.c_str(), c.value = c.value_text.c_str();
        return c;
    }
    // This picture is the last one of the page being shown.
    bool page_ends(uint64_t frame) const { return page >= 0 && frame >= opened + per_page * ((uint64_t)page + 1); }

private:
    // Cuts text at the first mark: the part before it is the answer, text goes on after it.
    static std::string_view cut(std::string_view &text, char mark) {
        const size_t n = std::min(text.find(mark), text.size());
        const std::string_view part = text.substr(0, n);
        text.remove_prefix(std::min(n + 1, text.size()));
        return part;
    }
    static bool whole_number(std::string_view text, uint64_t &out) {
        while (!text.empty() && text.front() == ' ') text.remove_prefix(1);
        const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), out);
        return error == std::errc() && end == text.data() + text.size();
    }
    void read_open(std::string_view text) {
        uint64_t n;
        if (whole_number(cut(text, ':'), n)) at = n;
        if (whole_number(text, n) && n) per_page = n;
    }
    // A group without a readable picture ends the script: running the rest at a wrong moment would only mislead.
    void read_changes(std::string_view text) {
        while (!text.empty()) {
            std::string_view group = cut(text, ';');
            if (group.empty()) continue;
            uint64_t frame;
            const size_t colon = group.find(':');
            if (colon == group.npos || !whole_number(group.substr(0, colon), frame)) return;
            group.remove_prefix(colon + 1);
            while (!group.empty()) {
                std::string_view value = cut(group, ',');
                if (value.find('=') == value.npos) continue;
                const std::string key(cut(value, '='));
                changes_.push_back({frame, (key.rfind("TOTK_", 0) ? "TOTK_" : "") + key, std::string(value), nullptr, nullptr});
            }
        }
    }

    std::vector<TestSet> changes_;
    size_t next_ = 0;
};
