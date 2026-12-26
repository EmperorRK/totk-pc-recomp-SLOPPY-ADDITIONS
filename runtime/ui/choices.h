// The lists behind the menu's choice rows (opt_choice_list), and what some of them hold. Without Dear ImGui and the
// settings: tests/menu_choices_test.cpp checks them alone.
#pragma once
#include <stdint.h>
#include <stdio.h>

#include <initializer_list>
#include <memory>
#include <string>
#include <utility>
#include <vector>

// Pairs of what totk.ini gets and what the menu shows for it, owned here, in the form opt_choice_list takes them. An
// empty value stands for "not set".
class Choices {
public:
    void add(std::string value, std::string shown) {
        entries_.push_back(std::make_unique<Entry>(Entry{std::move(value), std::move(shown)}));
        values_.push_back(entries_.back()->value.c_str());
        names_.push_back(entries_.back()->shown.c_str());
    }
    // Values that need no other name.
    void add(std::initializer_list<const char *> values) {
        for (const char *v : values) add(v, v);
    }
    const char *const *values() const { return values_.data(); }
    const char *const *names() const { return names_.data(); }
    int count() const { return (int)entries_.size(); }
    int find(const std::string &value) const {   // -1: not among them
        for (int i = 0; i < count(); i++)
            if (entries_[i]->value == value) return i;
        return -1;
    }

private:
    struct Entry { std::string value, shown; };
    std::vector<std::unique_ptr<Entry>> entries_;   // each stays where it is, as the pointers below point into it
    std::vector<const char *> values_, names_;
};

struct PixelSize {
    int w = 0, h = 0;
    bool operator==(const PixelSize &o) const { return w == o.w && h == o.h; }
    bool fits(const PixelSize &into) const { return w <= into.w && h <= into.h; }
    int64_t area() const { return (int64_t)w * h; }
    static bool read(const char *text, PixelSize &out) { return sscanf(text, "%dx%d", &out.w, &out.h) == 2; }
    std::string text(const char *between) const { return std::to_string(w) + between + std::to_string(h); }
    void add_to(Choices &list) const { list.add(text("x"), text(" \u00d7 ")); }   // written 1280x720, shown with a real times sign
};

// The window sizes to choose from, small to large: the usual ones that the monitor has room for. Always among them are
// 1920x1080, the default, and the size in use. monitor and in_use may be null when unknown.
inline std::vector<PixelSize> window_sizes(const PixelSize *monitor, const PixelSize *in_use) {
    const PixelSize standard{1920, 1080};
    std::vector<PixelSize> sizes;
    bool placed = !in_use;
    for (const PixelSize &usual : {PixelSize{1280, 720}, {1366, 768}, {1600, 900}, standard, {2560, 1440}, {3200, 1800}, {3840, 2160}}) {
        const bool same = in_use && usual == *in_use;
        if (!placed && !same && in_use->area() < usual.area()) sizes.push_back(*in_use), placed = true;
        placed |= same;
        if (same || usual == standard || !monitor || usual.fits(*monitor)) sizes.push_back(usual);
    }
    if (!placed) sizes.push_back(*in_use);
    return sizes;
}

// The widths the HUD can be held to in a picture of this shape: only those narrower than the picture itself. Shapes
// within 1 % are the same shape, as for rom_folders.c rom_hud_suffix and the setup.
inline std::vector<std::string> hud_width_caps(unsigned w, unsigned h) {
    std::vector<std::string> caps;
    if (!h) return caps;
    const double picture = (double)w / h * 0.99;
    if (21.0 / 9 < picture) caps.push_back("21:9");
    if (16.0 / 9 < picture) caps.push_back("16:9");
    return caps;
}
