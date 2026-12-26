// The menu's glyphs (menu_fonts.h).
#include "ui/menu_fonts.h"

#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

#include "imgui.h"
#include "backends/imgui_impl_vulkan.h"
#include "ui/amiibo_page.h"

extern "C" {
#include "cfg.h"
#include "cheats.h"
#include "mods.h"
#include "platform/platform.h"
#include "ui/menu.h"
#include "ui_text.h"
#include "ui/own_cfg.h"   // from here on cfg_value and its kin are the player's own values
void rt_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));   // host.h and vk.h are C only
void vk_queue_lock(void);
void vk_queue_unlock(void);
}

// Dear ImGui reads fonts with stb_truetype and ends the process when that fails. This second copy, private to this file,
// tries a font first; an assert in it only marks the font as bad.
static bool g_parser_objects;
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_assert(x) (void)((x) || (g_parser_objects = true))
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#include "imstb_truetype.h"
#pragma clang diagnostic pop

// Roboto Medium (Apache-2.0, ui/fonts/LICENSE-Roboto.txt)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wc23-extensions"   // #embed in C++
static const unsigned char kRoboto[] = {
#embed "fonts/Roboto-Medium.ttf"
};
#pragma clang diagnostic pop

// What is taken from the base font, as first and last character: Latin with the letters of French and Vietnamese,
// combining accents, Cyrillic, more Vietnamese, dashes, quotes and dots, and the arrow heads of link rows.
static const ImWchar kBaseGlyphs[] = {0x0020, 0x01B0, 0x0300, 0x0323, 0x0400, 0x052F, 0x1EA0, 0x1EF9,
                                      0x2010, 0x2027, 0x2039, 0x203A, 0};

// The languages whose characters come from a system font, with the text of their own name: the language list names each
// language in its own script, so all four are needed whatever the menu's language is.
static const struct EastAsian { const char *lang; UiTextId own_name; } kEastAsian[] = {
    {"ja", UI_MENU_LANGNAME_JA},
    {"ko", UI_MENU_LANGNAME_KO},
    {"zh-Hans", UI_MENU_LANGNAME_ZH_HANS},
    {"zh-Hant", UI_MENU_LANGNAME_ZH_HANT},
};

namespace {

// A font file: a header, then a directory of 16-byte entries (tag, checksum, offset, length) that name its tables.
// A collection (.ttc) holds several; ImGui takes the first.
class FontBytes {
public:
    FontBytes(const uint8_t *at, uint64_t size) : at_(at), size_(size) {}

    // stb_truetype follows offsets without looking where the file ends, so every table has to be inside it, and its own
    // set-up has to succeed. 100 bytes is what AddFontFromMemoryTTF asserts on.
    bool readable() const {
        if (!at_ || size_ <= 100 || size_ > INT_MAX) return false;
        const int first = stbtt_GetFontOffsetForIndex(at_, 0);
        if (first < 0 || !holds(first, 12)) return false;
        const uint32_t entries = at_[first + 4] * 256u + at_[first + 5];
        const uint64_t directory = (uint64_t)first + 12;
        if (!holds(directory, 16ull * entries)) return false;
        for (uint64_t entry = directory; entry < directory + 16ull * entries; entry += 16)
            if (!holds(number(entry + 8), number(entry + 12))) return false;
        g_parser_objects = false;
        stbtt_fontinfo parsed;
        return stbtt_InitFont(&parsed, at_, first) != 0 && !g_parser_objects;
    }

private:
    bool holds(uint64_t from, uint64_t length) const { return from <= size_ && length <= size_ - from; }
    uint64_t number(uint64_t from) const {
        uint32_t big_endian;
        memcpy(&big_endian, at_ + from, sizeof big_endian);
        return __builtin_bswap32(big_endian);
    }
    const uint8_t *at_;
    uint64_t size_;
};

// A font read from disk; empty when it is missing or cannot be used, with a log line for the second.
struct FontFile {
    std::unique_ptr<uint8_t, decltype(&free)> bytes{nullptr, free};
    uint64_t size = 0;

    bool read(const char *path) {
        bytes.reset(plat_file_read(path, &size));
        return bytes != nullptr;
    }
    bool check() {
        if (FontBytes(bytes.get(), size).readable()) return true;
        bytes.reset();
        return false;
    }
};

// What the glyphs on the GPU were made for. The font is the one asked for, also when it was refused: a bad file is read
// once, not for every picture.
struct {
    bool there;
    float scale;
    std::string lang, font;
} g_made;

const char *chosen_font() {
    const char *file = cfg_value("TOTK_MENU_FONT");
    return file ? file : "";
}

void collect(void *glyphs, const char *text) { static_cast<ImFontGlyphRangesBuilder *>(glyphs)->AddText(text); }

// Every character the menu can show in one of those languages: its name in the list, all of its catalog (the menu itself
// may be in it), and the names that come from the player's disk. A character left out draws as an empty box.
void glyphs_of(const EastAsian &l, ImVector<ImWchar> &out) {
    ImFontGlyphRangesBuilder glyphs;
    collect(&glyphs, ui_text_in("en", l.own_name));
    ui_text_visit(l.lang, collect, &glyphs);
    for (int i = 0, n = mods_count(); i < n; i++)
        if (const ModInfo *mod = mods_at(i)) collect(&glyphs, mod->name);
    for (int i = 0, n = cheats_count(); i < n; i++)
        if (const CheatInfo *cheat = cheats_info(i); cheat && cheat->name) collect(&glyphs, cheat->name);
    amiibo_collect_filenames(collect, &glyphs);
    glyphs.BuildRanges(&out);
}

}   // namespace

bool menu_fonts_stale(float scale) {
    return !g_made.there || g_made.scale != scale || g_made.lang != menu_text_lang() || g_made.font != chosen_font();
}

void menu_fonts_forget(void) { g_made.there = false; }

bool menu_fonts_build(float scale) {
    ImFontAtlas &atlas = *ImGui::GetIO().Fonts;
    atlas.Clear();
    // 26 pixels on a window of 1080 lines. Always whole pixels: at a broken size the horizontal strokes end between two
    // pixels and the text looks thin and washed out (34.67 at 1440 lines).
    const float px = floorf(26.0f * scale + 0.5f);

    ImFontConfig ours;   // the bytes are freed here, not by the atlas
    ours.FontDataOwnedByAtlas = false;
    const std::string chosen = chosen_font();
    FontFile player;
    if (!chosen.empty()) {
        const std::string path = "fonts/" + chosen;
        player.read(path.c_str());
        if (!player.check())
            rt_log("menu: menu font %s left out: the font parser cannot read it (%llu bytes); using the built-in font",
                   path.c_str(), (unsigned long long)player.size);
    }
    if (player.bytes) atlas.AddFontFromMemoryTTF(player.bytes.get(), (int)player.size, px, &ours, kBaseGlyphs);
    else atlas.AddFontFromMemoryTTF((void *)kRoboto, sizeof kRoboto, px, &ours, kBaseGlyphs);

    // A character that several fonts have is drawn by the first one merged. Japanese and Chinese share code points but
    // not the shape of the characters, so the menu's own language goes first.
    const std::string lang = menu_text_lang();
    std::vector<EastAsian> order(std::begin(kEastAsian), std::end(kEastAsian));
    std::stable_partition(order.begin(), order.end(), [&](const EastAsian &l) { return lang == l.lang; });
    std::vector<FontFile> files(order.size());
    std::vector<ImVector<ImWchar>> glyphs(order.size());   // the atlas points at both until its texture is made
    ImFontConfig merged = ours;
    merged.MergeMode = true;
    int found = 0;
    for (size_t i = 0; i < order.size(); i++) {
        char path[512];
        if (!plat_font_path(order[i].lang, path, sizeof path) || !files[i].read(path)) continue;
        if (!files[i].check()) {
            rt_log("menu: system font %s left out: the font parser cannot read it (%llu bytes)", path,
                   (unsigned long long)files[i].size);
            continue;
        }
        glyphs_of(order[i], glyphs[i]);
        atlas.AddFontFromMemoryTTF(files[i].bytes.get(), (int)files[i].size, px, &merged, glyphs[i].Data);
        found++;
    }

    vk_queue_lock();   // sending the texture submits on the game's queue and waits
    const bool sent = ImGui_ImplVulkan_CreateFontsTexture();
    vk_queue_unlock();
    rt_log("menu: font atlas at %.1f px (26 x %.3f), texture %dx%d, base font %s, menu language %s first, language "
           "names from %d of %d system fonts",
           px, scale, atlas.TexWidth, atlas.TexHeight, player.bytes ? chosen.c_str() : "built-in Roboto", lang.c_str(), found,
           (int)order.size());
    atlas.ClearInputData();   // from here on only the texture is used
    atlas.ClearTexData();
    g_made = {sent, scale, lang, chosen};
    return sent;
}

extern "C" int menu_font_check(void) {
    const uint64_t size = sizeof kRoboto;
    const auto refused = [&](auto damage) {
        std::vector<uint8_t> copy(kRoboto, kRoboto + size);
        damage(copy);
        return !FontBytes(copy.data(), copy.size()).readable();
    };
    return FontBytes(kRoboto, size).readable() &&
           refused([](std::vector<uint8_t> &f) { f.resize(4096); }) &&
           refused([](std::vector<uint8_t> &f) { f.resize(100); }) &&
           refused([](std::vector<uint8_t> &f) { memset(f.data(), 0, 4); }) &&   // no kind of font
           refused([](std::vector<uint8_t> &f) {                                 // no character map
               static const char tag[] = "cmap";
               auto at = std::search(f.begin(), f.end(), tag, tag + 4);
               if (at != f.end()) *at = '?';
           });
}
