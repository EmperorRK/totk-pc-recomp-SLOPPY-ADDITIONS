// The description of a mod's row (mod_text.h). It reads the list of mods and writes nothing.
#include "ui/mod_text.h"

#include <stdio.h>
#include <string.h>

extern "C" {
#include "cheats.h"
#include "ui_text.h"
}

namespace {

// Collects paragraphs with an empty line between them.
class Paragraphs {
public:
    template <class... Values> void add(UiTextId format, Values... values) {
        const char *const f = menu_text(format);
        const int n = snprintf(nullptr, 0, f, values...);
        if (n <= 0) return;
        if (!text_.empty()) text_ += "\n\n";
        const size_t at = text_.size();
        text_.resize(at + (size_t)n + 1);   // snprintf also writes the end mark
        snprintf(&text_[at], (size_t)n + 1, f, values...);
        text_.pop_back();
    }
    void add(UiTextId text) { add_text(menu_text(text)); }
    void go_on(UiTextId text) { text_ += std::string(" ") + menu_text(text); }   // in the paragraph before
    std::string take() { return std::move(text_); }

private:
    void add_text(const char *t) {
        if (!*t) return;
        if (!text_.empty()) text_ += "\n\n";
        text_ += t;
    }
    std::string text_;
};

void conflicts(const ModInfo &m, Paragraphs &out) {
    static const struct { UiTextId won, lost; } texts[MOD_PARTS] = {   // by ModPart
        {UI_MENU_MODS_OVERRIDES_FILES, UI_MENU_MODS_OVERRIDDEN},
        {UI_MENU_MODS_OVERRIDES_DATA, UI_MENU_MODS_DATA_OVERRIDDEN},
        {UI_MENU_MODS_OVERRIDES_CODE, UI_MENU_MODS_CODE_OVERRIDDEN},
    };
    for (int i = 0, n = mods_conflict_count(); i < n; i++) {
        const ModConflict &c = *mods_conflict_at(i);
        const bool lost = c.loser == m.id;
        if (!lost && c.winner != m.id) continue;
        if (const ModInfo *other = mods_by_id(lost ? c.winner : c.loser))
            out.add(lost ? texts[c.part].lost : texts[c.part].won, c.count, other->name);
    }
}

void cheats(const ModInfo &m, Paragraphs &out) {
    if (!(m.kind & MOD_CHEATS)) return;
    int own = 0;
    for (int i = 0, n = cheats_count(); i < n; i++) {
        const CheatInfo *c = cheats_info(i);
        if (c->kind != CHEAT_HEADING && !strcmp(c->mod, m.name)) own++;
    }
    if (own) out.add(UI_MENU_MODS_CHEATS, own);
    else out.add(UI_MENU_MODS_CHEATS_FILE, cheats_file());   // not read: the mod was off at the start
}

// What of its code runs, and what the mod is used without. A mod that stays off because of its code has that said by
// problem(), not twice.
void code(const ModInfo &m, Paragraphs &out) {
    const int sets = m.nsets, all = m.nsets + m.ndata;
    if (sets && m.overrides[0]) out.add(UI_MENU_MODS_REPLACES_BUILTIN, sets, m.overrides);
    else if (all) out.add(UI_MENU_MODS_EXEFS_ON, all);

    const bool off_for_its_module = m.problem == MOD_PLUGIN;
    if (m.plugin_off[0]) out.add(UI_MENU_MODS_PLUGIN_OFF, m.plugin_off);   // at the start it was not the one that was built in
    else if (m.plugin_hooks && m.problem == MOD_OK) out.add(UI_MENU_MODS_PLUGIN_ON, m.plugin_hooks);
    else if (m.plugin_note[0] && !off_for_its_module) out.add(UI_MENU_MODS_PLUGIN_REFUSED, m.plugin_file, m.plugin_note);

    if (m.code[0] && !off_for_its_module) out.add(UI_MENU_MODS_CODE_SKIPPED, m.code);
    if (m.unsupported && m.problem != MOD_EXEFS_UNSUPPORTED) out.add(UI_MENU_MODS_EXEFS_SKIPPED, m.unsupported, m.note);
}

void problem(const ModInfo &m, Paragraphs &out) {
    switch (m.problem) {
    case MOD_OK: return;
    case MOD_EMPTY: return out.add(UI_MENU_MODS_EMPTY);
    case MOD_BAD_NAME: return out.add(UI_MENU_MODS_BAD_NAME);
    case MOD_PACKED: return out.add(UI_MENU_MODS_PACKED);
    case MOD_MERGE_LATER: return out.add(UI_MENU_MODS_MERGE_LATER);
    case MOD_PARTS_LATER: return out.add(UI_MENU_MODS_PARTS_LATER);
    case MOD_EXEFS_LATER: return out.add(UI_MENU_MODS_EXEFS_LATER);
    case MOD_EXEFS_OTHER: return out.add(UI_MENU_MODS_EXEFS_OTHER);
    case MOD_EXEFS_UNSUPPORTED: return out.add(UI_MENU_MODS_EXEFS_UNSUPPORTED, m.note);
    case MOD_PLUGIN:
        if (!m.plugin_note[0]) return out.add(UI_MENU_MODS_SUBSDK);
        out.add(UI_MENU_MODS_PLUGIN_REFUSED, m.plugin_file, m.plugin_note);   // the build says why
        return out.go_on(UI_MENU_MODS_PLUGIN_STAYS_OFF);
    }
}

}   // namespace

std::string mod_description(const ModInfo &m) {
    Paragraphs text;
    text.add(UI_MENU_MODS_ROW_DESC, m.replaced, m.added);
    conflicts(m, text);
    if (m.other_version) text.add(UI_MENU_MODS_OTHER_VERSION, m.other_version);
    cheats(m, text);
    code(m, text);
    problem(m, text);
    text.add(UI_MENU_MODS_MOVE_HINT);
    return text.take();
}
