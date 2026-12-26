// The remapping page of the menu (binds_page.h). A change is made on a copy of the input tables (input_map.h). The page
// then writes the TOTK_BIND_* settings that describe the copy, and the input side takes them up at its next poll; nothing
// here touches the tables in use. The controller column belongs to one button layout (TOTK_PAD_LAYOUT), the one shown.
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <string>

#include "imgui.h"
#include "imgui_internal.h"   // ImTextCharToUtf8
#include "ui/binds_page.h"
#include "ui/option_rows.h"
#include "ui/press_wait.h"

extern "C" {
#include "cfg.h"
#include "input.h"
#include "platform/platform.h"
void rt_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));   // host.h would bring in cpu.h, C only
}

// Names and descriptions are found by counting on from the first one of their run in the catalog (ui_text.h).
#define SAME_RUN(first_text, last_text, first_id, last_id) \
    static_assert((last_text) - (first_text) == (last_id) - (first_id), #first_text " .. " #last_text " and their ids differ")
SAME_RUN(UI_BIND_A, UI_BIND_SHAKE, B_A, ACTION_COUNT - 1);
SAME_RUN(UI_BIND_DESC_A, UI_BIND_DESC_MINUS, B_A, B_MINUS);
SAME_RUN(UI_KEY_SPACE, UI_KEY_PAGEDOWN, KEY_SPACE, KEY_PAGEDOWN);
SAME_RUN(UI_PAD_SOUTH, UI_PAD_CAPTURE, PAD_SOUTH, PAD_COUNT - 1);
SAME_RUN(UI_PAD_SOUTH, UI_PAD_GUIDE, PAD_SOUTH, PAD_GUIDE);
#undef SAME_RUN
static UiTextId nth(UiTextId first, int n) { return (UiTextId)(first + n); }

// ---- the page's actions

enum ActionKind { PLAIN_BUTTON, DPAD, MOVE_STICK, CAMERA_STICK, SHAKE };
static ActionKind kind_of(int action) {
    return action == B_SHAKE ? SHAKE : action >= B_SR_LEFT ? CAMERA_STICK : action >= B_SL_LEFT ? MOVE_STICK
         : action >= B_LEFT ? DPAD : PLAIN_BUTTON;
}

// The groups from top to bottom. The shake moves the camera's stick, so it stands with the camera.
static const struct ActionGroup {
    UiTextId title;
    int count;
    uint8_t actions[16];
} kGroups[] = {
    {UI_BINDS_GROUP_BUTTONS, 16, {B_A, B_B, B_X, B_Y, B_L, B_R, B_ZL, B_ZR, B_STICK_L, B_STICK_R, B_PLUS, B_MINUS,
                                  B_UP, B_DOWN, B_LEFT, B_RIGHT}},
    {UI_BINDS_GROUP_MOVE, 4, {B_SL_UP, B_SL_DOWN, B_SL_LEFT, B_SL_RIGHT}},
    {UI_BINDS_GROUP_CAMERA, 5, {B_SR_UP, B_SR_DOWN, B_SR_LEFT, B_SR_RIGHT, B_SHAKE}},
};

static UiTextId description_of(int action) {
    static const UiTextId shared[] = {UI_BIND_DESC_A, UI_BIND_DESC_DPAD, UI_BIND_DESC_MOVE, UI_BIND_DESC_CAMERA,
                                      UI_BIND_DESC_SHAKE};
    const ActionKind kind = kind_of(action);
    return kind == PLAIN_BUTTON ? nth(UI_BIND_DESC_A, action) : shared[kind];
}

// ---- names of keys and buttons

// The name on the key itself where it has one: a word from the catalog, or the character the keyboard layout in use puts
// on a punctuation key. Letters, digits and F keys are called as in totk.ini, in capitals.
static std::string key_name(int key) {
    if (key == KEY_NONE) return {};
    if (key >= KEY_SPACE && key <= KEY_PAGEDOWN) return menu_text(nth(UI_KEY_SPACE, key - KEY_SPACE));
    static const char numpad[] = "0123456789+-*/.";
    static_assert(KEY_NUM_DECIMAL - KEY_NUM0 == sizeof numpad - 2, "one sign per numpad key");
    if (key >= KEY_NUM0 && key <= KEY_NUM_DECIMAL) {
        const char sign[2] = {numpad[key - KEY_NUM0], 0};
        char text[96];
        snprintf(text, sizeof text, menu_text(UI_KEY_NUM_FMT), sign);
        return text;
    }
    if (const uint32_t printed = input_key_char(key)) {
        char text[5];
        return ImTextCharToUtf8(text, printed);
    }
    std::string name = input_key_name(key);
    for (char &c : name) c = ImToUpper(c);
    return name;
}

// PlayStation pads, known by the cross on the bottom button, have names of their own printed on or used for these. They
// are the ones the PlayStation button prompts show (tools/button_icons.py playstation_icons), Share for Minus included.
static const struct { int pad; const char *name; } kPlayStation[] = {
    {PAD_L, "L1"}, {PAD_ZL, "L2"}, {PAD_LSTICK, "L3"}, {PAD_BACK, "Share"},
    {PAD_R, "R1"}, {PAD_ZR, "R2"}, {PAD_RSTICK, "R3"}, {PAD_START, "Options"},
};

const char *binds_pad_label(int pad) {
    if (pad == PAD_NONE) return "";
    if (input_pad_label(PAD_SOUTH) == PAD_LABEL_CROSS)
        for (const auto &own : kPlayStation)
            if (own.pad == pad) return own.name;
    const int printed = input_pad_label(pad);
    if (printed >= PAD_LABEL_A && printed <= PAD_LABEL_Y) {
        static const char *const letters[] = {"A", "B", "X", "Y"};
        return letters[printed - PAD_LABEL_A];
    }
    if (printed >= PAD_LABEL_CROSS && printed <= PAD_LABEL_TRIANGLE) {
        static const UiTextId shapes[] = {UI_PAD_CROSS, UI_PAD_CIRCLE, UI_PAD_SQUARE, UI_PAD_TRIANGLE};
        return menu_text(shapes[printed - PAD_LABEL_CROSS]);
    }
    return menu_text(nth(UI_PAD_SOUTH, pad - PAD_SOUTH));   // nothing known about it: where it is on the pad
}

// ---- changing a binding

// The controller column's layout: the open pad's, and with no pad open the one the setting would give an Xbox pad.
static int layout_shown(void) {
    const int open = input_pad_layout();
    return open < 0 ? input_pad_layout_pick(cfg_value("TOTK_PAD_LAYOUT"), 0) : open;
}

// Brings the TOTK_BIND_* settings in line with m, touching only those that say something else. An action back at its
// defaults has an empty line, and its setting is taken out of totk.ini.
static void write_lines(const InputMap *m) {
    char setting[48] = "TOTK_BIND_", line[INPUT_BINDING_TEXT_MAX];
    const char *const name = setting + strlen("TOTK_");
    char *const action_part = setting + strlen(setting);
    for (int action = 0; action < ACTION_COUNT; action++) {
        snprintf(action_part, sizeof setting - (size_t)(action_part - setting), "%s", input_action_name(action));
        const char *set = cfg_get(setting);
        input_map_line(m, action, line, sizeof line);
        if (!strcmp(set ? set : "", line)) continue;
        if (*line) cfg_set(setting, line);
        else cfg_reset(&name, 1);
        rt_log("menu: bind_%s = %s", action_part, *line ? line : "(default)");
    }
    opt_save_soon();
}

// What the last change did to another action, told after the description of the changed one for a while.
static struct {
    int action;
    uint64_t until;   // 0: nothing to tell
    char text[256];
} g_aside;

static void set_note(int action, UiTextId format, const char *first, const char *second) {
    g_aside.action = action;
    g_aside.until = plat_now_ns() + 5 * PressWait::SECOND;
    snprintf(g_aside.text, sizeof g_aside.text, menu_text(format), first, second);
}

static const char *action_name(int action) { return menu_text(nth(UI_BIND_A, action)); }

enum { PAD_CELL = 2, CELLS = 3 };   // cells 0 and 1 hold a key each

// input: a KEY_* or PAD_* id, 0 (none in both) empties the cell. A key has one action, so another action loses it; two
// controller buttons change places, so that no action is left without one.
static void bind(int action, int cell, int input) {
    InputMap edited;
    input_map_snapshot(&edited);
    if (cell == PAD_CELL) {
        const int swapped = input_map_set_pad(&edited, action, layout_shown(), input);
        if (swapped >= 0) set_note(action, UI_BINDS_SWAPPED, action_name(action), action_name(swapped));
    } else {
        const int robbed = input_map_set_key(&edited, action, cell, input);
        if (robbed >= 0) set_note(action, UI_BINDS_TAKEN, key_name(input).c_str(), action_name(robbed));
    }
    write_lines(&edited);
}

static void store_key(const char *setting, const char *key) {
    cfg_set(setting, key);
    opt_save_soon();
    rt_log("menu: %s = %s", setting + strlen("TOTK_"), key);
}

void binds_setting_keys(char names[ACTION_COUNT][BINDS_KEY_LEN], const char *keys[ACTION_COUNT]) {
    for (int action = 0; action < ACTION_COUNT; action++) {
        keys[action] = names[action];
        snprintf(names[action], BINDS_KEY_LEN, "BIND_%s", input_action_name(action));
    }
}

// ---- the wait for a press

// The cell that waits: one of an action's three, or the only one of a key setting.
struct Cell {
    int action, index;
    const char *setting;   // a key setting's TOTK_ name with label; NULL: the action's cell
    UiTextId label;

    const char *title() const { return setting ? menu_text(label) : action_name(action); }
    // Whether it takes this kind of press. The other device's presses mean something else.
    bool takes(int press) const { return press == (index == PAD_CELL ? INPUT_CAPTURE_PAD : INPUT_CAPTURE_KEY); }
    void put(int input) const {
        if (setting) store_key(setting, input_key_name(input));
        else bind(action, index, input);
    }
    void focus() const {   // opt_bind_row's names for its cells
        char id[64];
        if (setting) snprintf(id, sizeof id, "%s#%d", setting + strlen("TOTK_"), index);
        else snprintf(id, sizeof id, "BIND_%s#%d", input_action_name(action), index);
        opt_focus_key(id);
    }
};
static Cell g_cell;
static PressWait g_wait;

bool binds_modal(void) { return g_wait.shown(); }

static void wait_for(const Cell &cell) {
    g_cell = cell;
    g_wait.begin(plat_now_ns());
}

// The press comes from the devices (input_capture) and not from ImGui, so that Enter, the arrows or Q, which the menu
// uses itself, can be bound too. Esc ends the wait, and so does a controller button while a key is wanted: a player
// without a keyboard at hand gets out that way. A key does not end the wait for a controller button.
static void listen(uint64_t now) {
    int input = 0;
    const int press = input_capture(g_wait.first_look(), &input);
    const bool wanted = g_cell.takes(press);
    if (wanted) g_cell.put(input);
    g_wait.looked(now, wanted || press == INPUT_CAPTURE_CANCEL || press == INPUT_CAPTURE_PAD);
}

static void wait_window(void) {
    static const char id[] = "##bind_capture";
    if (!g_wait.shown()) return;
    if (!ImGui::IsPopupOpen(id)) ImGui::OpenPopup(id);
    const uint64_t now = plat_now_ns();
    if (g_wait.listening()) listen(now);

    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    const ImGuiWindowFlags plain = ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDecoration;
    if (!ImGui::BeginPopupModal(id, nullptr, plain)) return;
    char line[256];
    snprintf(line, sizeof line, menu_text(g_cell.index == PAD_CELL ? UI_BINDS_PRESS_PAD : UI_BINDS_PRESS_KEY),
             g_cell.title());
    ImGui::TextUnformatted(line);
    snprintf(line, sizeof line, menu_text(UI_BINDS_CANCEL_HINT), g_wait.seconds_left(now));
    ImGui::TextDisabled("%s", line);
    if (g_wait.may_leave(now)) {
        ImGui::CloseCurrentPopup();
        g_wait.leave();
        g_cell.focus();
    }
    ImGui::EndPopup();
}

// ---- the rows

// Draws a row and acts on it: a chosen cell starts to wait, a cleared one is emptied. While a cell waits the page behind
// the window takes nothing.
template <class Clear>
static void cells_row(const char *id, const char *label, UiTextId desc, const std::string (&text)[CELLS],
                      const bool (&open)[CELLS], const char *note, const Cell &cell, Clear &&clear) {
    const char *const shown[CELLS] = {text[0].c_str(), text[1].c_str(), text[2].c_str()};
    const int did = opt_bind_row(id, label, desc, shown, open, note);
    if (did < 0 || g_wait.shown()) return;
    const bool cleared = did >= 10;   // opt_bind_row: 10 + the cell
    if (cleared) {
        clear(did - 10);
    } else {
        Cell chosen = cell;
        chosen.index = did;
        wait_for(chosen);
    }
}

static void action_row(const InputMap &map, int layout, int action) {
    // A stick direction has no controller button to choose: the stick itself does it, and shakes itself too.
    const ActionKind kind = kind_of(action);
    const bool has_button = kind <= DPAD;
    uint8_t keys[INPUT_BINDING_MAX], pads[INPUT_PAD_BINDING_MAX];
    const int key_count = input_map_keys_of(&map, action, keys, INPUT_BINDING_MAX);
    std::string text[CELLS];
    for (int i = 0; i < PAD_CELL && i < key_count; i++) text[i] = key_name(keys[i]);
    if (!has_button) text[PAD_CELL] = menu_text(kind == MOVE_STICK ? UI_PAD_LSTICK : UI_PAD_RSTICK);
    else if (input_map_pads_of(&map, action, layout, pads, INPUT_PAD_BINDING_MAX)) text[PAD_CELL] = binds_pad_label(pads[0]);

    char id[BINDS_KEY_LEN];
    snprintf(id, sizeof id, "BIND_%s", input_action_name(action));
    const bool told = g_aside.action == action && plat_now_ns() < g_aside.until;
    cells_row(id, action_name(action), description_of(action), text, {true, true, has_button},
              told ? g_aside.text : nullptr, {action, 0, nullptr, UI_BIND_A}, [&](int cell) { bind(action, cell, 0); });
}

void binds_key_row(const char *setting, UiTextId label, UiTextId desc, const char *note) {
    // A name no key has is shown as it stands in totk.ini, so that the player sees what is wrong with it.
    const char *value = cfg_value(setting);
    const int key = input_key_id(value);
    const std::string text[CELLS] = {key != KEY_NONE ? key_name(key) : strcasecmp(value, "none") ? value : ""};
    cells_row(setting + strlen("TOTK_"), menu_text(label), desc, text, {true, false, false}, note,
              {0, 0, setting, label}, [&](int) { store_key(setting, "none"); });
}

static bool g_reset_chosen;   // by its row in this picture; done once the page is finished

void binds_rows(float scale, const char *layout_note) {
    InputMap map;
    int layout = 0;
    for (const ActionGroup &group : kGroups) {
        opt_group(group.title);
        if (&group == kGroups) {
            // The layout first: it moves the face buttons as a whole, and the controller cells below show its table. A remap
            // sits on top of it (input_map_set_pad), so changing it later still swaps the face buttons.
            static const UiTextId layouts[] = {UI_MENU_PAD_LAYOUT_AUTO, UI_MENU_PAD_LAYOUT_NINTENDO, UI_MENU_PAD_LAYOUT_XBOX,
                                               UI_MENU_PAD_LAYOUT_WESTERN};
            opt_choice("TOTK_PAD_LAYOUT", UI_MENU_PAD_LAYOUT, layouts, 4, UI_MENU_PAD_LAYOUT_BINDS_DESC, layout_note);
            input_map_snapshot(&map);
            layout = layout_shown();
            opt_text(UI_BINDS_HELP);
            opt_bind_header(UI_BINDS_COL_KEY1, UI_BINDS_COL_KEY2, UI_BINDS_COL_PAD);
        }
        for (int i = 0; i < group.count; i++) action_row(map, layout, group.actions[i]);
    }
    ImGui::Dummy(ImVec2(0, 6 * scale));
    g_reset_chosen = opt_button("##binds_reset", UI_BINDS_RESET, UI_BINDS_RESET_DESC);
}

static void reset_bindings(void) {
    char names[ACTION_COUNT][BINDS_KEY_LEN];
    const char *settings[ACTION_COUNT];
    binds_setting_keys(names, settings);
    rt_log("menu: reset %d button bindings", cfg_reset(settings, ACTION_COUNT));
    opt_save_soon();
    g_aside.until = 0;
}

void binds_after_page(void) {
    // The search index runs the page in a window of its own, and the menu may draw it in several passes: the capture
    // window belongs to the first pass on screen.
    static int frame = -1;
    if (opt_capturing() || frame == ImGui::GetFrameCount()) return;
    frame = ImGui::GetFrameCount();
    const bool reset = g_reset_chosen && !g_wait.shown();
    g_reset_chosen = false;
    if (reset) reset_bindings();
    wait_window();
}
