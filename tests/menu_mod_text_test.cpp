// What the Mods page says about a mod (ui/mod_text.cpp), with the English texts of ui_text.c. The mods and cheats are made up.
#include "ui/mod_text.h"

#include <string.h>
#include <vector>

extern "C" {
#include "cheats.h"
#include "ui_text.h"
}
#include "menu_parts_check.h"

static std::vector<ModConflict> g_conflicts;
static std::vector<CheatInfo> g_cheats;
static ModInfo g_other;

extern "C" {
int mods_conflict_count(void) { return (int)g_conflicts.size(); }
const ModConflict *mods_conflict_at(int i) { return &g_conflicts[i]; }
const ModInfo *mods_by_id(int id) { return id == g_other.id ? &g_other : nullptr; }
int cheats_count(void) { return (int)g_cheats.size(); }
const CheatInfo *cheats_info(int i) { return &g_cheats[i]; }
const char *cheats_file(void) { return "ABCD.txt"; }
}

template <class... V> static std::string say(UiTextId id, V... v) {
    char s[2048];
    snprintf(s, sizeof s, ui_text_in("en", id), v...);
    return s;
}
// The first and the last paragraph are always there.
static std::string between(const ModInfo &m) {
    const std::string got = mod_description(m), first = say(UI_MENU_MODS_ROW_DESC, m.replaced, m.added), last = say(UI_MENU_MODS_MOVE_HINT);
    if (got == first + "\n\n" + last) return "";
    CHECK(got.rfind(first + "\n\n", 0) == 0 && got.size() > first.size() + last.size() + 4 &&
          got.substr(got.size() - last.size() - 2) == "\n\n" + last);
    return got.substr(first.size() + 2, got.size() - first.size() - last.size() - 4);
}
#define PUT(field, text) snprintf(m.field, sizeof m.field, "%s", text)

int main(void) {
    static ModInfo m;
    const auto fresh = [] { m = {}; m.id = 7, m.replaced = 3, m.added = 4; snprintf(m.name, sizeof m.name, "Mine"); };
    g_other.id = 8;
    snprintf(g_other.name, sizeof g_other.name, "Other %%s 100%%");

    fresh();
    SAME(between(m), "");

    g_conflicts = {{7, 8, MOD_PART_FILES, 12}, {8, 7, MOD_PART_DATA, 5}, {8, 9, MOD_PART_CODE, 1}, {7, 99, MOD_PART_CODE, 1}, {7, 8, MOD_PART_CODE, 2}};
    SAME(between(m), say(UI_MENU_MODS_OVERRIDES_FILES, 12, g_other.name) + "\n\n" + say(UI_MENU_MODS_DATA_OVERRIDDEN, 5, g_other.name) +
                         "\n\n" + say(UI_MENU_MODS_OVERRIDES_CODE, 2, g_other.name));
    g_conflicts.clear();
    m.other_version = 6;
    SAME(between(m), say(UI_MENU_MODS_OTHER_VERSION, 6));

    fresh();
    m.kind = MOD_CHEATS;
    SAME(between(m), say(UI_MENU_MODS_CHEATS_FILE, "ABCD.txt"));
    g_cheats = {{"Title", "Mine", "", CHEAT_HEADING, 0, ""}, {"a", "Mine", "", CHEAT_CODE, 0, ""}, {"b", "Mine", "", CHEAT_DATA, 0, ""}, {"c", "Yours", "", CHEAT_CODE, 0, ""}};
    SAME(between(m), say(UI_MENU_MODS_CHEATS, 2));
    m.kind = MOD_ROMFS;
    SAME(between(m), "");

    fresh();
    m.nsets = 2, m.ndata = 3;
    SAME(between(m), say(UI_MENU_MODS_EXEFS_ON, 5));
    PUT(overrides, "a,b");
    SAME(between(m), say(UI_MENU_MODS_REPLACES_BUILTIN, 2, "a,b"));

    fresh();
    m.plugin_hooks = 9;
    SAME(between(m), say(UI_MENU_MODS_PLUGIN_ON, 9));
    PUT(plugin_off, "changed");
    SAME(between(m), say(UI_MENU_MODS_PLUGIN_OFF, "changed"));

    fresh();
    PUT(plugin_file, "subsdk3"), PUT(plugin_note, "why"), PUT(code, "subsdk9");
    SAME(between(m), say(UI_MENU_MODS_PLUGIN_REFUSED, "subsdk3", "why") + "\n\n" + say(UI_MENU_MODS_CODE_SKIPPED, "subsdk9"));
    m.problem = MOD_PLUGIN;   // off as a whole: the refusal once, and what it means in the same paragraph
    SAME(between(m), say(UI_MENU_MODS_PLUGIN_REFUSED, "subsdk3", "why") + " " + say(UI_MENU_MODS_PLUGIN_STAYS_OFF));
    m.plugin_note[0] = 0;
    SAME(between(m), say(UI_MENU_MODS_SUBSDK));

    fresh();
    m.unsupported = 2, PUT(note, "x.ips");
    SAME(between(m), say(UI_MENU_MODS_EXEFS_SKIPPED, 2, "x.ips"));
    m.problem = MOD_EXEFS_UNSUPPORTED;
    SAME(between(m), say(UI_MENU_MODS_EXEFS_UNSUPPORTED, "x.ips"));

    static const struct { ModProblem problem; UiTextId text; } plain[] = {
        {MOD_EMPTY, UI_MENU_MODS_EMPTY}, {MOD_BAD_NAME, UI_MENU_MODS_BAD_NAME}, {MOD_PACKED, UI_MENU_MODS_PACKED},
        {MOD_MERGE_LATER, UI_MENU_MODS_MERGE_LATER}, {MOD_PARTS_LATER, UI_MENU_MODS_PARTS_LATER},
        {MOD_EXEFS_LATER, UI_MENU_MODS_EXEFS_LATER}, {MOD_EXEFS_OTHER, UI_MENU_MODS_EXEFS_OTHER}};
    for (const auto &p : plain) {
        fresh();
        m.problem = p.problem;
        SAME(between(m), say(p.text));
    }
    return checked();
}
