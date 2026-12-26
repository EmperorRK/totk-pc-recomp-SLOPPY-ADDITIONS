// The Amiibo page of the menu: on the left the folder with the player's tag files, on the right the reader the game sees,
// with the tag that lies on it. The tags themselves are amiibo.c's.
#include <algorithm>
#include <cfloat>
#include <filesystem>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <string>
#include <utility>
#include <vector>

#include "imgui.h"
#include "ui/amiibo_page.h"
#include "ui/option_rows.h"

extern "C" {
#include "amiibo.h"
#include "cfg.h"
#include "folder_pick.h"
#include "native_cheats.h"
#include "platform/platform.h"
}

namespace fs = std::filesystem;

// ---- the folder

static const char kUp[] = "..", kDefaultFolder[] = "./amiibo";

struct Listed {
    std::string name;
    bool is_dir;
    int rank() const { return !is_dir ? 2 : name != kUp; }   // the way up, then the folders, then the files
    bool operator<(const Listed &other) const {
        return rank() != other.rank() ? rank() < other.rank() : name < other.name;
    }
};

static std::string g_current_dir;     // as the player gave it, which may be relative to the game's folder
static std::vector<Listed> g_entries;   // what refresh_dir found in it
static int g_chosen = -1;               // the selected one, by its place in g_entries

// The line at the foot of the page: what happened last, and to which file or folder. The text is made when it is drawn, so
// it follows a change of the menu's language.
static struct { UiTextId text; std::string name; } g_last = {UI_MENU_AMIIBO_READY, {}};
static bool folder_missing(void) { return g_last.text == UI_MENU_AMIIBO_NO_DIR; }

static bool g_new_names;   // the font atlas has not seen the names yet

static bool is_tag_file(const fs::path &file) {
    const std::string ending = file.extension().string();
    return !strcasecmp(ending.c_str(), ".bin") || !strcasecmp(ending.c_str(), ".nfc");
}

// Calls found(name, is_dir) for the folders and tag files in dir; false when there is no such folder. A drive that goes
// away meanwhile ends the list early. Nothing here may throw: the menu is drawn on the thread that shows the game.
template <class Found> static bool look_through(const fs::path &dir, Found &&found) {
    std::error_code gone;
    if (!fs::is_directory(dir, gone)) return false;
    fs::directory_iterator at(dir, fs::directory_options::skip_permission_denied, gone);
    while (!gone && at != fs::directory_iterator()) {
        std::error_code unreadable;
        const bool is_dir = at->is_directory(unreadable);
        if (!unreadable && (is_dir || is_tag_file(at->path()))) found(at->path().filename().string(), is_dir);
        at.increment(gone);
    }
    return true;
}

// The folder above, empty at the top. A relative folder's own top is where the path begins.
static fs::path above(const fs::path &dir) {
    const fs::path up = dir.parent_path();
    return up == dir ? fs::path() : up;
}

static void refresh_dir(void) {
    const fs::path dir(g_current_dir);
    g_chosen = -1;
    g_entries.clear();
    if (!above(dir).empty()) g_entries.push_back({kUp, true});
    // A missing folder is told and stays the player's choice; no other one takes its place.
    if (!look_through(dir, [](std::string name, bool is_dir) { g_entries.push_back({std::move(name), is_dir}); })) {
        g_entries.clear();
        g_last = {UI_MENU_AMIIBO_NO_DIR, g_current_dir};
        return;
    }
    std::sort(g_entries.begin(), g_entries.end());
    if (folder_missing()) g_last = {UI_MENU_AMIIBO_READY, {}};
    amiibo_request_font_rebuild();
}

// The player's choice of a folder: the only thing that writes the setting.
static void go_to_folder(const std::string &dir) {
    g_current_dir = dir;
    cfg_set("TOTK_AMIIBO_DIR", dir.c_str());
    refresh_dir();
}

static void enter(const Listed &folder) {
    const fs::path here(g_current_dir);
    go_to_folder((folder.name == kUp ? above(here) : here / folder.name).string());
}

static void tap(const Listed &file) {
    const std::string path = (fs::path(g_current_dir) / file.name).string();
    g_last = {amiibo_scan_and_tap(path.c_str()) ? UI_MENU_AMIIBO_TAPPED : UI_MENU_AMIIBO_LOAD_FAILED, file.name};
}

// The system's folder window (folder_pick.h) answers from a thread of its own; the page fetches the answer when it is next
// drawn.
static struct {
    PlatMutex lock = PLAT_MUTEX_INIT;
    bool open;
    std::string chosen;   // empty: no answer waits
} g_dialog;

static void dialog_answer(const char *path, void *) {
    plat_mutex_lock(&g_dialog.lock);
    g_dialog.open = false;
    g_dialog.chosen = path ? path : "";
    plat_mutex_unlock(&g_dialog.lock);
}

static void open_dialog(void) {
    plat_mutex_lock(&g_dialog.lock);
    g_dialog.open = true;
    plat_mutex_unlock(&g_dialog.lock);
    folder_pick(g_current_dir.c_str(), dialog_answer, nullptr);
}

// Takes a waiting answer; true while the window is still open.
static bool dialog_poll(void) {
    std::string chosen;
    plat_mutex_lock(&g_dialog.lock);
    const bool open = g_dialog.open;
    chosen.swap(g_dialog.chosen);
    plat_mutex_unlock(&g_dialog.lock);
    if (!chosen.empty()) go_to_folder(chosen);
    return open;
}

// ---- the left pane

static void folder_pane(bool dialog_open) {
    ImGui::TextWrapped("%s", g_current_dir.c_str());
    ImGui::Spacing();
    ImGui::BeginDisabled(dialog_open);
    if (ImGui::Button(menu_text(UI_MENU_AMIIBO_OPEN))) open_dialog();
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button(menu_text(UI_MENU_AMIIBO_DEFAULT_DIR))) go_to_folder(kDefaultFolder);
    ImGui::SameLine();
    if (ImGui::Button(menu_text(UI_MENU_AMIIBO_REFRESH))) refresh_dir();
    ImGui::Separator();
    ImGui::TextDisabled("%s", menu_text(UI_MENU_AMIIBO_PICK));

    ImGui::BeginChild("##file_list", ImVec2(0, 0), true);
    if (folder_missing()) {
        char told[512];
        snprintf(told, sizeof told, menu_text(UI_MENU_AMIIBO_NO_DIR), g_current_dir.c_str());
        ImGui::TextWrapped("%s", told);
    }
    // A click selects. A double click opens a folder or taps a file; A on the controller opens a folder as well, but does not
    // tap: the tap has a button of its own, which A reaches.
    int opened = -1;
    for (int i = 0; i < (int)g_entries.size(); i++) {
        const Listed &e = g_entries[i];
        if (!ImGui::Selectable((e.is_dir ? e.name + "/" : e.name).c_str(), i == g_chosen, ImGuiSelectableFlags_AllowDoubleClick))
            continue;
        g_chosen = i;
        if (ImGui::IsMouseDoubleClicked(0) || (e.is_dir && ImGui::IsKeyPressed(ImGuiKey_GamepadFaceDown))) opened = i;
    }
    if (opened >= 0) {
        const Listed e = g_entries[opened];   // a copy: opening a folder replaces the list
        if (e.is_dir) enter(e);
        else tap(e);
    }
    ImGui::EndChild();
}

// ---- the right pane

static void part(void) {
    ImGui::Spacing();
    ImGui::Separator();
}

static bool wide_button(UiTextId text) {
    return ImGui::Button(menu_text(text), ImVec2(ImGui::GetContentRegionAvail().x, 0));
}

static void reader_state(void) {
    static const struct { AmiiboDeviceState state; UiTextId text; ImVec4 color; } known[] = {
        {AMIIBO_DEV_STATE_INITIALIZED, UI_MENU_AMIIBO_STATE_IDLE, {0.8f, 0.8f, 0.8f, 1}},   // also for a state not listed
        {AMIIBO_DEV_STATE_SEARCHING, UI_MENU_AMIIBO_STATE_SEARCHING, {1, 0.8f, 0.2f, 1}},
        {AMIIBO_DEV_STATE_TAG_FOUND, UI_MENU_AMIIBO_STATE_FOUND, {0.3f, 0.9f, 0.3f, 1}},
        {AMIIBO_DEV_STATE_TAG_MOUNTED, UI_MENU_AMIIBO_STATE_MOUNTED, {0.2f, 0.9f, 1, 1}},
        {AMIIBO_DEV_STATE_UNAVAILABLE, UI_MENU_AMIIBO_STATE_OFF, {0.9f, 0.3f, 0.3f, 1}},
    };
    const AmiiboDeviceState now = amiibo_get_reader_state();
    const auto *shown = known;
    for (const auto &k : known)
        if (k.state == now) shown = &k;
    ImGui::TextUnformatted(menu_text(UI_MENU_AMIIBO_STATE));
    ImGui::SameLine();
    ImGui::TextColored(shown->color, "%s", menu_text(shown->text));
}

static void tap_controls(void) {
    const Listed *file = g_chosen >= 0 && !g_entries[g_chosen].is_dir ? &g_entries[g_chosen] : nullptr;
    ImGui::TextUnformatted(menu_text(UI_MENU_AMIIBO_FILE));
    if (file) ImGui::TextColored(ImVec4(1, 1, 0.4f, 1), "%s", file->name.c_str());
    else ImGui::TextDisabled("%s", menu_text(UI_MENU_AMIIBO_NO_FILE));
    ImGui::BeginDisabled(!file);
    if (wide_button(UI_MENU_AMIIBO_TAP) && file) tap(*file);
    ImGui::EndDisabled();
    ImGui::Spacing();
    if (wide_button(UI_MENU_AMIIBO_REMOVE)) {
        amiibo_remove_tag();
        g_last = {UI_MENU_AMIIBO_REMOVED, {}};
    }
}

static void auto_remove_controls(void) {
    bool on = amiibo_get_auto_remove();
    if (ImGui::Checkbox(menu_text(UI_MENU_AMIIBO_AUTO_REMOVE), &on)) amiibo_set_auto_remove(on);
    if (!on) return;
    float seconds = amiibo_get_auto_remove_delay_s();
    ImGui::TextUnformatted(menu_text(UI_MENU_AMIIBO_HOLD));   // on a line of its own: the pane is too narrow for both
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::SliderFloat("##amiibo_hold", &seconds, 1, 6, menu_text(UI_MENU_AMIIBO_SECONDS)))
        amiibo_set_auto_remove_delay_s(seconds);
}

static void cheat_controls(void) {
    // Unlimited amiibo: the Cheats tab's native switch of the same name (native_cheats.c), shown here too because this
    // is where a player scans. Greyed out on a game version whose build does not carry the patch set.
    for (int i = 0, n = native_cheats_count(); i < n; i++) {
        if (strcmp(native_cheats_key(i), "TOTK_CHEAT_AMIIBO")) continue;
        bool unlimited = native_cheats_on(i) != 0;
        ImGui::BeginDisabled(!native_cheats_live(i));
        if (ImGui::Checkbox(menu_text(UI_MENU_NATIVE_AMIIBO), &unlimited)) {
            native_cheats_set(i, unlimited);
            opt_save_soon();
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", menu_text(UI_MENU_NATIVE_AMIIBO_DESC));
    }
    // Rare drops: the Cheats tab's selector of the same name. Picking a value sets the setting; native_cheats_frame
    // switches the value's patch set at the next frame, as for the Cheats tab's row.
    for (int i = 0, n = native_cheats_choice_count(); i < n; i++) {
        if (strcmp(native_cheats_choice_key(i), "TOTK_CHEAT_AMIIBO_DROPS")) continue;
        int sel = native_cheats_choice_selected(i);
        ImGui::BeginDisabled(!native_cheats_choice_live(i));
        ImGui::TextUnformatted(menu_text(UI_MENU_NATIVE_AMIIBO_DROPS));
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::BeginCombo("##amiibo_drops", native_cheats_choice_label(i, sel))) {
            for (int j = 0, nv = native_cheats_choice_n(i); j < nv; j++)
                if (ImGui::Selectable(native_cheats_choice_label(i, j), j == sel) && j != sel) {
                    cfg_set(native_cheats_choice_key(i), native_cheats_choice_value(i, j));
                    opt_save_soon();
                }
            ImGui::EndCombo();
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", menu_text(UI_MENU_NATIVE_AMIIBO_DROPS_DESC));
    }
}

static std::string hex(const uint8_t *bytes, int n, const char *between) {
    std::string out;
    for (int i = 0; i < n; i++) {
        char two[3];
        snprintf(two, sizeof two, "%02x", bytes[i]);
        out += i ? between : "";
        out += two;
    }
    return out;
}

static void tag_facts(void) {
    ImGui::TextUnformatted(menu_text(UI_MENU_AMIIBO_TAG));
    if (!amiibo_has_tag()) {
        ImGui::TextDisabled("%s", menu_text(UI_MENU_AMIIBO_NO_TAG));
        return;
    }
    const AmiiboInfo &tag = *amiibo_get_current_info();
    ImGui::Text(menu_text(UI_MENU_AMIIBO_TAG_FILE), tag.filename);
    ImGui::Text(menu_text(UI_MENU_AMIIBO_TAG_ID), hex(tag.character_id, 3, "").c_str(), tag.series_id, tag.numbering_id,
                tag.nfp_type);
    ImGui::Text(menu_text(UI_MENU_AMIIBO_TAG_UID), hex(tag.uuid, 7, ":").c_str());   // an NTAG215 has seven bytes
}

static void last_event(void) {
    char told[512];
    snprintf(told, sizeof told, menu_text(g_last.text), g_last.name.c_str());
    ImGui::TextDisabled(menu_text(UI_MENU_AMIIBO_STATUS), told);
}

// ---- the page

void tab_amiibo(float scale) {
    (void)scale;   // everything here is measured by the font, which has the scale in it
    if (g_current_dir.empty()) {   // the first time
        const char *set = cfg_get("TOTK_AMIIBO_DIR");
        g_current_dir = set && *set ? set : kDefaultFolder;
        refresh_dir();
    }
    const bool dialog_open = dialog_poll();

    const float content_h = ImGui::GetContentRegionAvail().y;
    // The same split the settings tabs use, and the same gold divider between the two panes: this page is part of the
    // menu, so it splits where the rest of it does and moves with the same drag.
    const float pair_w = ImGui::GetContentRegionAvail().x;
    const float pair_gap = 24;
    const float left_w = pair_w * opt_split() - pair_gap * 0.5f;
    const float right_w = pair_w - left_w - pair_gap;

    const ImVec4 heading_col = ImGui::GetStyle().Colors[ImGuiCol_TabSelectedOverline];
    ImGui::BeginChild("##amiibo_explorer", ImVec2(left_w, content_h), true);
    ImGui::TextColored(heading_col, "%s", menu_text(UI_MENU_AMIIBO_DIR));
    folder_pane(dialog_open);
    ImGui::EndChild();

    ImGui::SameLine(0, 0);
    {
        // the divider itself, drawn where the split falls; dragging it here would be a second place to move the same
        // figure, so the settings tabs own the drag and this page follows it
        ImVec2 lp = ImGui::GetCursorScreenPos();
        ImU32 div_col = ImGui::ColorConvertFloat4ToU32(ImVec4(heading_col.x, heading_col.y, heading_col.z, 0.43f));
        ImGui::GetWindowDrawList()->AddLine(ImVec2(lp.x + pair_gap * 0.5f, lp.y),
                                            ImVec2(lp.x + pair_gap * 0.5f, lp.y + content_h),
                                            div_col, 1.0f);
        ImGui::Dummy(ImVec2(pair_gap, content_h));
    }

    ImGui::SameLine(0, 0);

    ImGui::BeginChild("##amiibo_controls", ImVec2(right_w, content_h), true);
    ImGui::TextColored(heading_col, "%s", menu_text(UI_MENU_AMIIBO_READER));
    ImGui::Separator();
    reader_state();
    part();
    tap_controls();
    part();
    auto_remove_controls();
    cheat_controls();
    part();
    tag_facts();
    part();
    last_event();
    ImGui::EndChild();
}

// Collect amiibo filenames for font glyph building: this line is where tests/amiibo_directory_check.py resumes after the page.
void amiibo_collect_filenames(void (*callback)(void *, const char *), void *ctx) {
    look_through(g_current_dir.empty() ? kDefaultFolder : g_current_dir, [&](const std::string &name, bool is_dir) {
        if (!is_dir) callback(ctx, name.c_str());
    });
}

void amiibo_request_font_rebuild(void) { g_new_names = true; }

extern "C" bool amiibo_check_font_rebuild(void) { return std::exchange(g_new_names, false); }
