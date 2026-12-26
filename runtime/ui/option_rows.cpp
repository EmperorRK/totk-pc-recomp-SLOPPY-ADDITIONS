// Clean-room ImGui settings rows (runtime/ui/option_rows.h): one line each, for keyboard, gamepad and mouse, in a list that
// ui/menu_dock.inc lays out, with the row's description in a box of its own and long choices in a list beside the panel.
// Changes apply immediately via cfg_set/cfg_reset and persist to totk.ini after a short debounce window.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>
#include <unordered_map>

#include "imgui.h"
#include "imgui_internal.h"

#include "menu_palette.h"   // the custom palette string the warning colour reads (a C header, its own guards)
#include "ui/gfx_costs.h"
#include "ui/option_rows.h"

extern "C" {
#include "cfg.h"
#include "platform/platform.h"
#include "ui_text.h"
void rt_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
}
#include "ui/own_cfg.h"   // the rows show and edit the player's own values

// ---- Theme-reactive palette ----

struct RowTheme {
    ImVec4 warn_col;
    ImU32 accent;
    ImU32 label_fg;
    ImU32 muted_fg;
    ImU32 disabled_fg;
    ImU32 value_active;
    ImU32 fill_focus;
    ImU32 fill_hover;
    ImU32 fill_idle;
    ImU32 stroke_idle;
    ImU32 cell_disabled;
    ImU32 badge_fg;
};

// The warning colour: the custom palette's last slot (menu_palette.h) while TOTK_MENU_THEME=custom holds a
// valid palette, a light shade of the logo's skin for TOTK_MENU_THEME=rk, the page's light or dark constant otherwise. Parsed once per frame; query_row_theme runs
// for every row.
static ImVec4 row_warn_col(bool is_light) {
    static int frame = -1;
    static uint32_t warn = 0;
    static bool valid = false;
    const int f = ImGui::GetFrameCount();
    if (f != frame) {
        frame = f;
        valid = false;
        warn = 0;
        const char *theme = cfg_value("TOTK_MENU_THEME");
        if (theme && !strcmp(theme, "rk")) warn = 0xE4BEA9, valid = true;   // the logo theme: its skin lightened
        if (theme && !strcmp(theme, "custom")) {
            const char *v = cfg_value("TOTK_MENU_COLORS");
            uint32_t pal[MENU_PALETTE_SLOTS];
            if (v && menu_palette_parse(v, pal) == MENU_PALETTE_SLOTS) warn = pal[MENU_PALETTE_SLOTS - 1], valid = true;
        }
    }
    if (!valid) return is_light ? ImVec4(0.70f, 0.23f, 0.09f, 1.0f) : ImVec4(0.95f, 0.64f, 0.38f, 1.0f);
    ImVec4 c;
    c.x = ((warn >> 16) & 0xFF) / 255.0f;
    c.y = ((warn >> 8) & 0xFF) / 255.0f;
    c.z = (warn & 0xFF) / 255.0f;
    c.w = 1.0f;
    return c;
}

static RowTheme query_row_theme(void) {
    const ImGuiStyle &st = ImGui::GetStyle();
    const ImVec4 bg = st.Colors[ImGuiCol_WindowBg];
    const bool is_light = (bg.x + bg.y + bg.z) > 1.5f;
    const ImVec4 nav = st.Colors[ImGuiCol_NavCursor];

    RowTheme t = {};
    t.accent = ImGui::ColorConvertFloat4ToU32(nav);
    t.label_fg = ImGui::ColorConvertFloat4ToU32(st.Colors[ImGuiCol_Text]);
    t.muted_fg = ImGui::ColorConvertFloat4ToU32(st.Colors[ImGuiCol_TextDisabled]);

    if (is_light) {
        t.disabled_fg = IM_COL32(140, 132, 118, 255);
        t.value_active = IM_COL32(20, 18, 14, 255);
        t.fill_focus = IM_COL32(172, 112, 38, 46);
        t.fill_hover = IM_COL32(92, 74, 50, 24);
        t.fill_idle = IM_COL32(82, 68, 46, 16);
        t.stroke_idle = IM_COL32(74, 60, 40, 54);
        t.cell_disabled = IM_COL32(74, 60, 40, 22);
        t.badge_fg = IM_COL32(152, 78, 20, 255);
    } else {
        t.disabled_fg = IM_COL32(114, 114, 106, 255);
        t.value_active = IM_COL32(252, 252, 248, 255);
        t.fill_focus = IM_COL32(255, 255, 255, 38);
        t.fill_hover = IM_COL32(255, 255, 255, 20);
        t.fill_idle = IM_COL32(0, 0, 0, 42);
        t.stroke_idle = IM_COL32(255, 255, 255, 36);
        t.cell_disabled = IM_COL32(255, 255, 255, 14);
        t.badge_fg = IM_COL32(224, 174, 102, 255);
    }
    // The Ryan Keijzer theme (TOTK_MENU_THEME=rk) uses only the channel logo's colours: the dark constants above
    // become the smile's white for values, shades of its skin and hair for the quieter text and its teal for notes.
    const char *theme = cfg_value("TOTK_MENU_THEME");
    if (theme && !strcmp(theme, "rk")) {
        t.disabled_fg = IM_COL32(110, 68, 41, 255);     // the hair lightened, #6E4429
        t.value_active = IM_COL32(255, 255, 255, 255);
        t.badge_fg = IM_COL32(58, 212, 184, 255);       // the logo teal
    }
    t.warn_col = row_warn_col(is_light);
    return t;
}

// ---- Page, description, drawer, inline editor, and save state ----

enum {
    ROW_ACT_NONE    = 0,
    ROW_ACT_PREV    = -1,
    ROW_ACT_NEXT    = 1,
    ROW_ACT_PRESS   = 2,
    ROW_ACT_MOVE_UP = 3,
    ROW_ACT_MOVE_DN = 4,
    ROW_ACT_COMMIT  = 5,
    ROW_ACT_DRAG    = 6,   // the slider track: g_host.drag holds the place on it, 0..1
};

struct DescEntry {
    char body[UI_DESC_BYTES];
    const char *long_body;
    const char *cost_line;
    char key[64];
    char title[160];
    char value[160];
    char note[512];       // the row's own note, or why it is greyed out
    char def_text[64];    // the default as the row would show it, "" while the row is at it
    bool restart;         // read at start
};

struct DrawerState {
    bool open;
    bool pick_mode;
    int close_frame;
    int count;
    int current;
    char key[64];
    char (*values)[160];     // cap of each, grown to the longest list opened
    char (*labels)[96];
    int cap;
    char picked_key[64];
    int picked_index;
    char changed_key[64];   // a setting the list just wrote: its row reports the change on its next draw
};

struct EditorState {
    char active_id[64];
    char text[140];  // the longest entries: one of the spawner's custom values, a name and a value of 63 characters each, and a chat message (127)
    int cancel_frame;
    int drawn_frame;   // when its row was last drawn: a page left while typing ends the entry (opt_entry_active)
};

struct UiState {
    float scale;
    float split_ratio;
    bool split_loaded;

    bool want_first_focus;
    bool claim_first_focus;
    char target_focus_key[64];
    char last_focused_key[64];
    bool repeat_fast;

    bool disable_pending;
    const char *disable_reason;
    const char *long_desc_pending;

    DescEntry desc_hover;
    DescEntry desc_focus;
    DescEntry desc_first;
    DescEntry desc_visible;
    char desc_page[48];       // the page the shown description came from
    bool desc_follow_first;   // opt_desc_follow_first: this frame shows the first row's description

    DrawerState drawer;
    EditorState editor;

    uint64_t save_deadline_ns;
    bool save_warned;
};

// ---- Capture (opt_capture): the rows a function would draw, reported instead of drawn, for the menu's search index.
static struct {
    OptCaptureFn fn;
    void *ctx;
    char group[128];
} g_cap;

// The value each live-only (restart) setting had the first time a row showed it: what the running game uses. A row
// says a restart is needed only while its value differs, so changing a setting back clears the note.
static std::unordered_map<std::string, std::string> g_start_values;

static bool differs_from_start(const char *key) {
    const char *now = cfg_value(key);
    auto it = g_start_values.find(key);
    if (it == g_start_values.end()) {
        g_start_values.emplace(key, now ? now : "");
        return false;
    }
    return it->second != (now ? now : "");
}

int opt_restarts_due(void) {
    int n = 0;
    for (const auto &e : g_start_values) {
        const char *now = cfg_value(e.first.c_str());
        n += e.second != (now ? now : "");
    }
    return n;
}

// The -1 sentinels (a drawer or editor never closed or cancelled) cannot come from a designated initializer: that
// would leave every other field unmentioned.
static UiState g_ui = [] {
    UiState u = {};
    u.scale = 1.0f;
    u.drawer.close_frame = -1;
    u.editor.cancel_frame = -1;
    return u;
}();

// ---- The list (opt_host_begin) ui/menu_dock.inc lays out from its page plan. The row functions of ui/menu.cpp make
// every row; a rule picks the ones wanted in this pass and may rename them.
static struct {
    bool on;               // between opt_host_begin and opt_host_end
    OptRuleFn rule;
    void *ctx;
    const char *label;     // the name the rule gave the row being drawn
    int flags;             // OPT_* of the row being drawn
    bool more;             // the whole description shows, not its first sentence
    float drag;
    char reset_key[64];    // "Set back" in the description: this row goes to its default when it is next drawn
    char drawn_first[64];
    ImVec2 pop_at;         // where the choice list opens
    bool pop_new;
    float desc_h;
    int typable_frame;     // when a row that takes a typed value last had the cursor
} g_host;

// True when the rule leaves this row out: nothing is drawn, and what was set aside for the row is dropped with it.
static bool host_skips(const char *key) {
    if (!g_host.on || g_cap.fn) return false;
    g_host.label = nullptr;
    g_host.flags = OPT_SHOW;
    if (g_host.rule) g_host.flags = g_host.rule(g_host.ctx, key, &g_host.label);
    if (g_host.flags) return false;
    g_ui.disable_pending = false;
    g_ui.disable_reason = nullptr;
    g_ui.long_desc_pending = nullptr;
    return true;
}

static bool host_text(void) {
    const char *none = nullptr;
    return !g_host.rule || g_host.rule(g_host.ctx, nullptr, &none) != OPT_SKIP;
}

// ---- Persistence helpers ----

void opt_save_soon(void) {
    g_ui.save_deadline_ns = plat_now_ns() + 400000000ull;
}

int opt_save_tick(int force) {
    if (!g_ui.save_deadline_ns) return 0;
    if (!force && plat_now_ns() < g_ui.save_deadline_ns) return 1;
    g_ui.save_deadline_ns = 0;
    if (!cfg_save() && !g_ui.save_warned) {
        g_ui.save_warned = true;
        rt_log("menu: unable to write totk.ini; changes apply for this session only");
    }
    return 0;
}

static void write_cfg_value(const char *key, const char *value) {
    if (value && *value) {
        cfg_set(key, value);
    } else {
        const char *k = key;
        cfg_reset(&k, 1);
    }
    opt_save_soon();
}

// ---- Layout and focus configuration ----

float opt_split(void) {
    if (!g_ui.split_loaded) {
        double saved = cfg_double("TOTK_MENU_SPLIT");
        g_ui.split_ratio = (saved >= 0.30 && saved <= 0.80) ? (float)saved : 0.58f;
        g_ui.split_loaded = true;
    }
    return g_ui.split_ratio;
}

void opt_focus_first(void) {
    g_ui.want_first_focus = true;
    g_ui.last_focused_key[0] = 0;
}

void opt_focus_restore(void) {
    g_ui.editor.active_id[0] = 0;   // an entry the menu was closed on
    if (g_ui.last_focused_key[0]) opt_focus_key(g_ui.last_focused_key);
    else opt_focus_first();
}

const char *opt_focused_key(void) { return g_ui.last_focused_key; }

void opt_capture(OptCaptureFn fn, void *ctx) {
    g_cap.fn = fn;
    g_cap.ctx = ctx;
    g_cap.group[0] = 0;
}

bool opt_capturing(void) { return g_cap.fn != nullptr; }

void opt_test_pick(const char *key, const char *value) {
    write_cfg_value(key, value);
    snprintf(g_ui.drawer.changed_key, sizeof g_ui.drawer.changed_key, "%s", key);
}

void opt_focus_key(const char *key) {
    snprintf(g_ui.target_focus_key, sizeof g_ui.target_focus_key, "%s", key ? key : "");
}

void opt_disable_next_text(const char *note) {
    g_ui.disable_pending = true;
    g_ui.disable_reason = note;
}

void opt_disable_next(UiTextId note) {
    opt_disable_next_text(menu_text(note));
}

void opt_desc_follow_first(void) { g_ui.desc_follow_first = true; }

void opt_long_desc_next(const char *text) {
    g_ui.long_desc_pending = (text && *text) ? text : nullptr;
}

bool opt_list_open(void) {
    return g_ui.drawer.open || g_ui.drawer.close_frame == ImGui::GetFrameCount();
}

bool opt_entry_active(void) {
    if (g_ui.editor.active_id[0] && ImGui::GetFrameCount() - g_ui.editor.drawn_frame > 1) g_ui.editor.active_id[0] = 0;
    return g_ui.editor.active_id[0] != 0 || g_ui.editor.cancel_frame == ImGui::GetFrameCount();
}

// ---- The list of a choice row ----

static void open_choice_drawer(const char *key, const char *const *values, const char *const *labels, int n, int cur,
                               bool pick_mode) {
    DrawerState &d = g_ui.drawer;
    snprintf(d.key, sizeof d.key, "%s", key);
    if (n > d.cap) {
        void *v = realloc(d.values, (size_t)n * sizeof *d.values);
        if (v) d.values = (char (*)[160])v;
        void *l = realloc(d.labels, (size_t)n * sizeof *d.labels);
        if (l) d.labels = (char (*)[96])l;
        if (!v || !l) return;
        d.cap = n;
    }
    for (int i = 0; i < n; i++) {
        snprintf(d.values[i], sizeof d.values[i], "%s", values ? values[i] : "");
        snprintf(d.labels[i], sizeof d.labels[i], "%s", labels[i]);
    }
    d.count = n;
    d.current = cur;
    d.pick_mode = pick_mode;
    d.open = true;
    g_host.pop_new = true;
}

static void render_choice_drawer(void) {
    DrawerState &d = g_ui.drawer;
    for (int i = 0; i < d.count; i++) {
        ImGui::PushID(i);
        if (ImGui::Selectable(d.labels[i], i == d.current)) {
            if (d.pick_mode) {
                snprintf(d.picked_key, sizeof d.picked_key, "%s", d.key);
                d.picked_index = i;
            } else {
                write_cfg_value(d.key, d.values[i]);
                snprintf(d.changed_key, sizeof d.changed_key, "%s", d.key);
            }
            d.open = false;
        }
        if (i == d.current) {
            ImGui::SetItemDefaultFocus();
            if (ImGui::IsWindowAppearing()) ImGui::SetScrollHereY(0.5f);
        }
        ImGui::PopID();
    }
    if (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        d.open = false;
        d.close_frame = ImGui::GetFrameCount();
    }
}

// A row function's rows stand between these: ids of their own, inside the list (opt_host_begin) or a capture.
void opt_begin(const char *id, float scale) {
    (void)scale;
    g_cap.group[0] = 0;
    ImGui::PushID(id);
}

void opt_end(void) { ImGui::PopID(); }

// ---- Core option row rendering and navigation ----

struct RowDisplay {
    const char *value;
    bool is_default;
    bool show_stepper;
    const char *sub_note;
    ImU32 swatch;    // the colour box of a colour row (opt_color_row), an ImGui 0xAABBGGRR colour
    bool has_swatch;
    const char *def_text = nullptr;   // the default value as the row shows it
    float frac = -1.0f;               // a slider's place between its ends, 0..1; below 0 none
    int fold = 0;                     // a closed (1) or open (2) group
};

static int draw_host_row(const char *key, const char *label, const char *desc, const RowDisplay &disp, bool movable,
                         const char *disabled, const char *long_body);
static void host_desc(DescEntry &d, const char *key, const char *label, const char *desc, const RowDisplay &disp,
                      const CfgMeta *meta, const char *disabled, const char *long_body, bool changed);

static void apply_focus_if_targeted(const char *id_key) {
    bool exact = g_ui.target_focus_key[0] && !strcmp(id_key, g_ui.target_focus_key);
    if (!g_ui.claim_first_focus && !exact) return;
    ImGui::SetFocusID(ImGui::GetItemID(), ImGui::GetCurrentWindow());
    ImGui::SetNavCursorVisible(true);
    if (g_ui.claim_first_focus) ImGui::SetScrollY(0.0f);
    else ImGui::ScrollToItem(ImGuiScrollFlags_KeepVisibleEdgeY);
    g_ui.claim_first_focus = false;
    if (exact) g_ui.target_focus_key[0] = 0;
}

// A row label left of its value, from x to max_x. Translations run longer than the English, and a label cut at the
// value's edge loses its last letters with no sign that anything is missing. A label that does not fit is drawn
// smaller, down to 80 % of the row's font size, centred on the same line; one still too wide is shortened at a
// character boundary and ends in an ellipsis.
static void draw_fitted_label(ImDrawList *dl, ImFont *font, float fs, float x, float y, float max_x, ImU32 col,
                              const char *label) {
    const float room = max_x - x;
    if (room <= 0.0f) return;
    const float w = font->CalcTextSizeA(fs, FLT_MAX, 0.0f, label).x;
    if (w <= room) {
        dl->AddText(font, fs, ImVec2(x, y), col, label);
        return;
    }
    const float lfs = fmaxf(fs * 0.8f, fs * room / w);
    const float ly = y + (fs - lfs) * 0.5f;
    if (font->CalcTextSizeA(lfs, FLT_MAX, 0.0f, label).x <= room) {
        dl->AddText(font, lfs, ImVec2(x, ly), col, label);
        return;
    }
    const char *dots = font->FindGlyphNoFallback(0x2026) ? "\xE2\x80\xA6" : "...";
    const float dots_w = font->CalcTextSizeA(lfs, FLT_MAX, 0.0f, dots).x;
    size_t n = strlen(label);
    while (n > 0) {
        do n--; while (n > 0 && (label[n] & 0xC0) == 0x80);   // back to the start of a UTF-8 character
        while (n > 0 && label[n - 1] == ' ') n--;
        if (font->CalcTextSizeA(lfs, FLT_MAX, 0.0f, label, label + n).x + dots_w <= room) break;
    }
    dl->AddText(font, lfs, ImVec2(x, ly), col, label, label + n);
    float tw = font->CalcTextSizeA(lfs, FLT_MAX, 0.0f, label, label + n).x;
    dl->AddText(font, lfs, ImVec2(x + tw, ly), col, dots);
}

static int draw_option_row(const char *key, const char *label, const char *desc, const RowDisplay &disp, bool movable) {
    const CfgMeta *meta = cfg_meta(key);
    const char *disabled = g_ui.disable_pending ? g_ui.disable_reason : nullptr;
    const char *long_body = g_ui.long_desc_pending;
    g_ui.disable_pending = false;
    g_ui.disable_reason = nullptr;
    g_ui.long_desc_pending = nullptr;
    if (g_cap.fn) {
        if (meta && !meta->live) differs_from_start(key);   // from here on "needs a restart" has a value to compare
        g_cap.fn(g_cap.ctx, key, label, desc, g_cap.group, disp.value, disabled);
        return ROW_ACT_NONE;
    }
    g_ui.disable_pending = disabled != nullptr;   // host_skips drops them with a row left out
    if (!g_host.on || host_skips(key)) return ROW_ACT_NONE;
    g_ui.disable_pending = false;
    return draw_host_row(key, g_host.label ? g_host.label : label, desc, disp, movable, disabled, long_body);
}

bool opt_area(const char *id, const char *label) {
    if (g_cap.fn) {
        g_cap.fn(g_cap.ctx, id, label, "", g_cap.group, "", nullptr);
        return false;
    }
    return g_host.on && !host_skips(id);
}

void opt_custom_item(const char *id, const char *label, const char *desc) {
    if (ImGui::IsItemHovered() || ImGui::IsItemActive())
        host_desc(g_ui.desc_hover, id, label, desc, RowDisplay{"", true, false, nullptr}, nullptr, nullptr, nullptr, false);
}

static int draw_catalog_row(const char *key, UiTextId label, UiTextId desc, const RowDisplay &disp) {
    return draw_option_row(key, menu_text(label), menu_text(desc), disp, false);
}

// ---- Inline keyboard entry ----

// OPT_ACCEPT_NAME in a row's accept list: the letters too (capitals with Shift) and '_' (Shift and minus), for the
// actor name row (ui/cheats_tab.cpp spawn_rows)
static char poll_typed_char(const char *allowed_extra) {
    if (strstr(allowed_extra, OPT_ACCEPT_NAME)) {
        bool shift = ImGui::GetIO().KeyShift;
        for (int k = 0; k < 26; k++)
            if (ImGui::IsKeyPressed((ImGuiKey)(ImGuiKey_A + k))) return (char)((shift ? 'A' : 'a') + k);
        if (shift && ImGui::IsKeyPressed(ImGuiKey_Minus)) return '_';
    }
    // A row that takes words (the armor sets' names: an accept list with a space): the letters, Shift for capitals,
    // and the space bar, ahead of the hex digits and the 'x' below.
    if (strchr(allowed_extra, ' ')) {
        for (int k = 0; k < 26; k++)
            if (ImGui::IsKeyPressed((ImGuiKey)(ImGuiKey_A + k)))
                return (char)((ImGui::GetIO().KeyShift ? 'A' : 'a') + k);
        if (ImGui::IsKeyPressed(ImGuiKey_Space)) return ' ';
        if (ImGui::IsKeyPressed(ImGuiKey_Apostrophe)) return '\'';
    }
    for (int d = 0; d < 10; d++) {
        if (ImGui::IsKeyPressed((ImGuiKey)(ImGuiKey_0 + d)) || ImGui::IsKeyPressed((ImGuiKey)(ImGuiKey_Keypad0 + d)))
            return (char)('0' + d);
    }
    static const struct {
        ImGuiKey key;
        char ch;
    } symbols[] = {
        {ImGuiKey_Period, '.'},
        {ImGuiKey_KeypadDecimal, '.'},
        {ImGuiKey_Comma, '.'},   // the decimal sign of many keyboards
        {ImGuiKey_Minus, '-'},
        {ImGuiKey_KeypadSubtract, '-'},
        {ImGuiKey_X, 'x'},
        {ImGuiKey_Equal, '='},   // the spawner's custom values
        {ImGuiKey_KeypadMultiply, 'x'},
        // The hex digits of a colour row (opt_color_row); the strchr gate below lets only the characters the
        // row's accept list holds through.
        {ImGuiKey_A, 'a'}, {ImGuiKey_B, 'b'}, {ImGuiKey_C, 'c'},
        {ImGuiKey_D, 'd'}, {ImGuiKey_E, 'e'}, {ImGuiKey_F, 'f'},
    };
    for (const auto &sym : symbols) {
        if (strchr(allowed_extra, sym.ch) && ImGui::IsKeyPressed(sym.key)) {
            if (sym.ch == '-' && ImGui::GetIO().KeyShift && strchr(allowed_extra, '_')) return '_';
            return sym.ch;
        }
    }
    if (strchr(allowed_extra, '#') && ImGui::IsKeyPressed(ImGuiKey_3) && ImGui::GetIO().KeyShift) return '#';
    return 0;
}

static int draw_editable_row(const char *id, const char *label, const char *desc, const RowDisplay &idle_disp,
                             const char *allowed_extra, bool pad_opens_edit, char *out, size_t cap,
                             const char *range = nullptr) {
    // The index run (opt_capture) draws no row: whether this one has the cursor, and what was typed, is not its to read.
    if (g_cap.fn) return draw_option_row(id, label, desc, idle_disp, false);
    if (host_skips(id)) return ROW_ACT_NONE;
    bool locked = g_ui.disable_pending || cfg_from_env(id) != 0;
    bool editing = g_ui.editor.active_id[0] != 0 && !strcmp(g_ui.editor.active_id, id);
    if (editing && locked) {
        g_ui.editor.active_id[0] = 0;
        editing = false;
    }

    if (!editing) {
        int act = draw_option_row(id, label, desc, idle_disp, false);
        const bool here = !locked && !g_ui.drawer.open && ImGui::IsItemFocused();
        if (here) g_host.typable_frame = ImGui::GetFrameCount();
        char ch = here ? poll_typed_char(allowed_extra) : 0;
        if (ch && strchr("xXyYhHqQeE", ch)) ch = 0;   // the menu's own keys
        if (ch == ' ') ch = 0;   // Space is also the keyboard's press: it starts typing without a leading space
        bool open_now = ch != 0 || (act == ROW_ACT_PRESS &&
                                    (pad_opens_edit || !ImGui::IsKeyPressed(ImGuiKey_GamepadFaceDown, false)));
        if (!open_now) return act;
        snprintf(g_ui.editor.active_id, sizeof g_ui.editor.active_id, "%s", id);
        g_ui.editor.drawn_frame = ImGui::GetFrameCount();
        g_ui.editor.text[0] = ch;
        g_ui.editor.text[1] = 0;
        return ROW_ACT_NONE;
    }

    g_ui.editor.drawn_frame = ImGui::GetFrameCount();
    char cursor_val[sizeof g_ui.editor.text + 2];
    snprintf(cursor_val, sizeof cursor_val, "%s_", g_ui.editor.text);
    bool takes_name = strstr(allowed_extra, OPT_ACCEPT_NAME) != nullptr;
    char hint[256];
    snprintf(hint, sizeof hint, range ? "%s (%s)" : "%s",
             menu_text(takes_name ? UI_MENU_ENTRY_NAME_HINT : UI_MENU_ENTRY_HINT), range);
    RowDisplay edit_disp = {cursor_val, false, false, hint};
    int act = draw_option_row(id, label, desc, edit_disp, false);

    // Before the focus check: the library takes Esc as leaving the row, so the row has lost the cursor by now.
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)) {
        g_ui.editor.active_id[0] = 0;
        g_ui.editor.cancel_frame = ImGui::GetFrameCount();
        opt_focus_key(id);
        return ROW_ACT_NONE;
    }
    // The cursor went to another row, or the mouse was pressed anywhere else (a tab or a button takes no cursor). That
    // sets a value as Enter does. A row that takes words needs Enter, A or a click on it, as setting one may act at once
    // (the spawner's name row makes the actor), so there the text is dropped.
    const bool clicked_away = ImGui::IsMouseClicked(0) &&
                              !ImGui::IsMouseHoveringRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    if (!ImGui::IsItemFocused() || clicked_away) {
        g_ui.editor.active_id[0] = 0;
        if (takes_name || strchr(allowed_extra, ' ') || !g_ui.editor.text[0]) return ROW_ACT_NONE;
        snprintf(out, cap, "%s", g_ui.editor.text);
        return ROW_ACT_COMMIT;
    }

    size_t len = strlen(g_ui.editor.text);
    if (ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_V, false)) {
        const char *clip = ImGui::GetClipboardText();
        if (clip) {
            bool allow_words = strchr(allowed_extra, ' ') != nullptr;
            for (const char *p = clip; *p && len + 1 < sizeof g_ui.editor.text - 4; p++) {
                unsigned char c = (unsigned char)*p;
                if (c < 0x20 || c > 0x7e) continue;
                bool ok = (c >= '0' && c <= '9') || strchr(allowed_extra, (char)c) != nullptr ||
                          (allow_words && ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '\''));
                if (ok) g_ui.editor.text[len++] = (char)c;
            }
            g_ui.editor.text[len] = 0;
        }
    } else {
        char ch = poll_typed_char(allowed_extra);
        if (ch && len + 1 < sizeof g_ui.editor.text - 4) {
            g_ui.editor.text[len++] = ch;
            g_ui.editor.text[len] = 0;
        }
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Backspace) && len > 0) g_ui.editor.text[--len] = 0;

    // Space presses the focused row (ImGui's keyboard activate), which would set the text; on a row that takes
    // words it typed a space instead, so only Enter, A or a click sets it there
    if (act == ROW_ACT_PRESS && strchr(allowed_extra, ' ') && ImGui::IsKeyDown(ImGuiKey_Space)) act = ROW_ACT_NONE;
    bool enter = ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false);
    if (act != ROW_ACT_PRESS && !enter) return ROW_ACT_NONE;
    // The second click of a double-click: the first one opened the entry, so an empty one stays open.
    if (len == 0 && ImGui::IsMouseReleased(0)) return ROW_ACT_NONE;

    g_ui.editor.active_id[0] = 0;
    if (len == 0) return ROW_ACT_NONE;
    snprintf(out, cap, "%s", g_ui.editor.text);
    return ROW_ACT_COMMIT;
}

// ---- Public row widgets ----

void opt_group(UiTextId title) {
    opt_group_text(menu_text(title));
}

void opt_group_text(const char *title) {
    if (g_cap.fn) {
        snprintf(g_cap.group, sizeof g_cap.group, "%s", title);
        return;
    }
    if (g_host.on && host_text()) opt_host_heading(title);
}

void opt_text(UiTextId text, bool warn) {
    opt_text_str(menu_text(text), warn);
}

void opt_text_str(const char *text, bool warn) {
    if (g_cap.fn || !g_host.on || !host_text()) return;
    const float pad = 18.0f * g_ui.scale;
    ImGui::Dummy(ImVec2(0.0f, 2.0f * g_ui.scale));
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + pad);
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - pad);
    ImGui::SetWindowFontScale(0.88f);
    ImGui::PushStyleColor(ImGuiCol_Text, warn ? query_row_theme().warn_col : ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
    ImGui::TextUnformatted(text);
    ImGui::PopStyleColor();
    ImGui::SetWindowFontScale(1.0f);
    ImGui::PopTextWrapPos();
    ImGui::Dummy(ImVec2(0.0f, 4.0f * g_ui.scale));
}

bool opt_toggle(const char *key, UiTextId label, UiTextId desc, bool inverted) {
    if (host_skips(key)) return false;
    const CfgMeta *meta = cfg_meta(key);
    bool cur_set = cfg_stored_bool(key) != 0;
    bool def_set = meta && strcmp(meta->def, "0") != 0;
    bool shown_on = cur_set != inverted;
    RowDisplay disp = {menu_text(shown_on ? UI_MENU_ON : UI_MENU_OFF), cur_set == def_set, false, nullptr};
    disp.def_text = menu_text(def_set != inverted ? UI_MENU_ON : UI_MENU_OFF);
    if (g_host.flags & OPT_SHOWN_HIDDEN) {   // a "Hide ..." switch, named after the thing it hides
        disp.value = opt_host_word(cur_set ? 1 : 0);
        disp.def_text = opt_host_word(def_set ? 1 : 0);
    }
    if (!draw_catalog_row(key, label, desc, disp)) return false;
    write_cfg_value(key, cur_set ? "0" : "1");
    return true;
}

bool opt_button(const char *id, UiTextId label, UiTextId desc, const char *value) {
    RowDisplay disp = {value ? value : "", false, false, nullptr};
    return draw_catalog_row(id, label, desc, disp) == ROW_ACT_PRESS;
}

int opt_text_row(const char *id, const char *label, const char *value, const char *note, const char *desc,
                 bool movable) {
    RowDisplay disp = {value ? value : "", false, false, note};
    return draw_option_row(id, label, desc, disp, movable);
}

int opt_swatch_row(const char *id, const char *label, const char *value, const char *desc, ImU32 color) {
    RowDisplay disp = {value, false, false, nullptr, color, true};
    return draw_option_row(id, label, desc, disp, false);
}

bool opt_toggle_text(const char *id, const char *label, const char *desc, bool on, const char *value) {
    RowDisplay disp = {value ? value : menu_text(on ? UI_MENU_ON : UI_MENU_OFF), !on, false, on ? nullptr : ""};
    return draw_option_row(id, label, desc, disp, false) != ROW_ACT_NONE;
}

static bool draw_choice_common(const char *key, const char *label, const char *desc, const char *const *values,
                               const char *const *names, int n, int cur, const char *note) {
    if (host_skips(key)) return false;
    const CfgMeta *meta = cfg_meta(key);
    const char *live_val = cfg_stored(key);
    if (cur < 0) {
        for (int i = 0; i < n; i++) {
            if (!strcmp(values[i], live_val)) {
                cur = i;
                break;
            }
        }
    }
    int def_idx = -1;
    for (int i = 0; meta && i < n; i++) {
        if (!strcmp(values[i], meta->def)) {
            def_idx = i;
            break;
        }
    }

    // A value picked from the list was written by the drawer (render_choice_drawer) after this row drew; the row returns
    // true now, so a caller's change handler (the colour profile's preset) runs for a list pick as for left and right.
    const bool listed = !g_cap.fn && g_ui.drawer.changed_key[0] && !strcmp(g_ui.drawer.changed_key, key);
    if (listed) g_ui.drawer.changed_key[0] = 0;
    RowDisplay disp = {cur >= 0 ? names[cur] : live_val, cur == def_idx, true, note};
    if (def_idx >= 0) disp.def_text = names[def_idx];
    int act = draw_option_row(key, label, desc, disp, false);
    if (listed) return true;
    if (n <= 0 || act == ROW_ACT_NONE) return false;

    if (n > 2) {
        if (act == ROW_ACT_PRESS) {
            open_choice_drawer(key, values, names, n, cur, false);
            return false;
        }
        if (act == ROW_ACT_PREV || act == ROW_ACT_NEXT) {
            int next_idx = cur < 0 ? 0 : cur + act;
            if (next_idx < 0) next_idx = 0;
            if (next_idx >= n) next_idx = n - 1;
            if (next_idx != cur) {
                write_cfg_value(key, values[next_idx]);
                return true;
            }
        }
        return false;
    }

    int next_idx;
    if (cur < 0) next_idx = 0;
    else if (act == ROW_ACT_PRESS) next_idx = (cur + 1) % n;
    else {
        next_idx = cur + act;
        if (next_idx < 0) next_idx = 0;
        if (next_idx >= n) next_idx = n - 1;
    }
    if (next_idx == cur) return false;
    write_cfg_value(key, values[next_idx]);
    return true;
}

bool opt_choice_list(const char *key, UiTextId label, const char *const *values, const char *const *names, int n,
                     UiTextId desc, int cur, const char *note) {
    return draw_choice_common(key, menu_text(label), menu_text(desc), values, names, n, cur, note);
}

bool opt_choice_text(const char *id, const char *label, const char *const *values, const char *const *names, int n,
                     const char *desc, int cur, const char *note) {
    return draw_choice_common(id, label, desc, values, names, n, cur, note);
}

bool opt_choice(const char *key, UiTextId label, const UiTextId *names, int n, UiTextId desc, const char *note) {
    enum { MAX_ITEMS = 32 };
    if (host_skips(key)) return false;
    const CfgMeta *meta = cfg_meta(key);
    const char *values[MAX_ITEMS];
    const char *labels[MAX_ITEMS];
    char scratch[256];
    int count = 0;
    if (meta && !meta->def[0]) values[count++] = "";
    snprintf(scratch, sizeof scratch, "%s", (meta && meta->values) ? meta->values : "");
    for (char *p = scratch, *sep; *p && count < MAX_ITEMS; p = sep) {
        sep = strchr(p, '|');
        if (sep) *sep++ = 0;
        else sep = p + strlen(p);
        values[count++] = p;
    }
    if (n > count) n = count;
    for (int i = 0; i < n; i++) labels[i] = menu_text(names[i]);
    return opt_choice_list(key, label, values, labels, n, desc, -1, note);
}

bool opt_pick_text(const char *id, const char *label, const char *const *names, int n, int *cur, const char *desc,
                   const char *note) {
    if (host_skips(id)) return false;
    if (!g_cap.fn && g_ui.drawer.picked_key[0] && !strcmp(g_ui.drawer.picked_key, id)) {
        g_ui.drawer.picked_key[0] = 0;
        *cur = g_ui.drawer.picked_index;
        return true;
    }
    if (n <= 0) return false;
    if (*cur < 0 || *cur >= n) *cur = 0;
    RowDisplay disp = {names[*cur], false, n > 1, note};
    int act = draw_option_row(id, label, desc, disp, false);
    if (act == ROW_ACT_PRESS) open_choice_drawer(id, nullptr, names, n, *cur, true);
    if ((act == ROW_ACT_PREV && *cur > 0) || (act == ROW_ACT_NEXT && *cur + 1 < n)) *cur += act;
    return false;
}

bool opt_number_entry(const char *id, const char *key, UiTextId label, UiTextId desc, int lo, int hi, int cur,
                      const char *fmt) {
    if (cfg_from_env(key)) opt_disable_next(UI_MENU_SET_BY_ENV);
    char shown[32], typed[16];
    if (cur < lo) snprintf(shown, sizeof shown, "-");
    else snprintf(shown, sizeof shown, fmt, cur);
    RowDisplay disp = {shown, false, true, nullptr};
    char range[72], from[32], to[32];
    snprintf(from, sizeof from, fmt, lo);
    snprintf(to, sizeof to, fmt, hi);
    snprintf(range, sizeof range, "%s .. %s", from, to);
    int act = draw_editable_row(id, menu_text(label), menu_text(desc), disp, "", true, typed, sizeof typed, range);
    int val;
    if (act == ROW_ACT_COMMIT) val = atoi(typed);
    else if (act == ROW_ACT_PREV || act == ROW_ACT_NEXT) val = (cur < lo ? lo : cur) + act * (g_ui.repeat_fast ? 10 : 1);
    else return false;
    if (val < lo) val = lo;
    if (val > hi) val = hi;
    if (val == cur) return false;
    char buf[16];
    snprintf(buf, sizeof buf, "%d", val);
    write_cfg_value(key, buf);
    return true;
}

bool opt_typed_row(const char *id, UiTextId label, UiTextId desc, const char *value, const char *accept, char *out,
                   size_t cap) {
    RowDisplay disp = {value ? value : "", false, false, nullptr};
    return draw_editable_row(id, menu_text(label), menu_text(desc), disp, accept, true, out, cap) == ROW_ACT_COMMIT;
}

bool opt_color_row(const char *id, UiTextId label, UiTextId desc, ImU32 cur, char *out, size_t cap) {
    char hex[16];
    snprintf(hex, sizeof hex, "#%06X", cur & 0x00FFFFFFu);
    ImU32 sw = IM_COL32((cur >> 16) & 0xFF, (cur >> 8) & 0xFF, cur & 0xFF, 0xFF);
    RowDisplay disp = {hex, false, false, nullptr, sw, true};
    return draw_editable_row(id, menu_text(label), menu_text(desc), disp, "abcdef#", true, out, cap) ==
           ROW_ACT_COMMIT;
}

bool opt_slider(const char *key, UiTextId label, float lo, float hi, UiTextId desc, float step, const char *fmt,
                const char *note, const char *fallback) {
    if (host_skips(key)) return false;
    const char *raw = cfg_get(key);
    const char *src_key = (fallback && !(raw && *raw)) ? fallback : key;
    const CfgMeta *meta = cfg_meta(src_key);
    if (fallback && meta && !meta->def[0]) meta = cfg_meta(fallback);

    double cur_val = cfg_stored_double(src_key);
    double def_val = (meta && meta->def[0]) ? strtod(meta->def, nullptr) : lo;
    char shown[48];
    snprintf(shown, sizeof shown, fmt, cur_val);
    RowDisplay disp = {shown, fabs(cur_val - def_val) < step * 0.01, true, note};
    char def_shown[48];
    snprintf(def_shown, sizeof def_shown, fmt, def_val);
    disp.def_text = def_shown;
    disp.frac = (float)((cur_val - lo) / (hi - lo));

    char typed[24];
    char range[64];
    snprintf(range, sizeof range, "%g .. %g", lo, hi);
    int act = draw_editable_row(key, menu_text(label), menu_text(desc), disp, lo < 0.0f ? ".-" : ".", false, typed,
                                sizeof typed, range);
    if (act == ROW_ACT_NONE) return false;

    double next_val;
    if (act == ROW_ACT_COMMIT) {
        char *end = nullptr;
        next_val = strtod(typed, &end);
        if (end == typed) return false;
        if (next_val < lo) next_val = lo;
        if (next_val > hi) next_val = hi;
        if (step >= 1.0f) next_val = round(next_val);
    } else if (act == ROW_ACT_DRAG) {
        next_val = lo + round((hi - lo) * g_host.drag / step) * step;
        if (next_val > hi) next_val = hi;
    } else {
        int mult = (g_ui.repeat_fast && (hi - lo) > 40.0f * step) ? 10 : 1;
        next_val = round(cur_val / step) * step + (act == ROW_ACT_PRESS ? step : act * step * mult);
        if (act == ROW_ACT_PRESS && next_val > hi + step * 0.01) next_val = lo;
        if (next_val < lo) next_val = lo;
        if (next_val > hi) next_val = hi;
        if (step < 1.0f) next_val = round(next_val / step) * step;
    }
    if (fabs(next_val - cur_val) < 1e-6) return false;

    char buf[32];
    if (step >= 1.0f) snprintf(buf, sizeof buf, "%d", (int)lround(next_val));
    else snprintf(buf, sizeof buf, "%.4g", next_val);
    bool match_fallback = fallback && fabs(next_val - cfg_stored_double(fallback)) < step * 0.01;
    write_cfg_value(key, match_fallback ? "" : buf);
    return true;
}

bool opt_slider_text(const char *id, const char *label, float *val, float def_val, float lo, float hi,
                     const char *desc, float step, const char *fmt, const char *note) {
    double cur_val = *val;
    char shown[48];
    snprintf(shown, sizeof shown, fmt, cur_val);
    if (host_skips(id)) return false;
    RowDisplay disp = {shown, fabs(cur_val - def_val) < step * 0.25, true, note};
    disp.frac = (float)((cur_val - lo) / (hi - lo));

    char typed[24];
    char range[64];
    snprintf(range, sizeof range, "%g .. %g", lo, hi);
    int act = draw_editable_row(id, label, desc, disp, lo < 0.0f ? ".-" : ".", false, typed, sizeof typed, range);
    if (act == ROW_ACT_NONE) return false;

    double next_val;
    if (act == ROW_ACT_COMMIT) {
        char *end = nullptr;
        next_val = strtod(typed, &end);
        if (end == typed) return false;
        if (next_val < lo) next_val = lo;
        if (next_val > hi) next_val = hi;
        if (step >= 1.0f) next_val = round(next_val);
    } else if (act == ROW_ACT_DRAG) {
        next_val = lo + round((hi - lo) * g_host.drag / step) * step;
        if (next_val > hi) next_val = hi;
    } else {
        int mult = (g_ui.repeat_fast && (hi - lo) > 40.0f * step) ? 10 : 1;
        next_val = round(cur_val / step) * step + (act == ROW_ACT_PRESS ? step : act * step * mult);
        if (act == ROW_ACT_PRESS && next_val > hi + step * 0.01) next_val = lo;
        if (next_val < lo) next_val = lo;
        if (next_val > hi) next_val = hi;
        if (step < 1.0f) next_val = round(next_val / step) * step;
    }
    if (fabs(next_val - cur_val) < 1e-6) return false;
    *val = (float)next_val;
    return true;
}

bool opt_slider_word(const char *key, UiTextId label, float lo, float hi, float cur, UiTextId desc, float step,
                     const char *fmt, const char *word, const char *word_text) {
    if (host_skips(key)) return false;
    const char *raw = cfg_get(key);
    bool is_word = word && *word && raw && !strcasecmp(raw, word);
    double cur_val = is_word ? hi : (cur >= 0.0f ? cur : cfg_stored_double(key));
    const CfgMeta *meta = cfg_meta(key);
    double def_val = (meta && meta->def[0]) ? strtod(meta->def, nullptr) : lo;

    char shown[48];
    if (is_word) snprintf(shown, sizeof shown, "%s", (word_text && *word_text) ? word_text : word);
    else snprintf(shown, sizeof shown, fmt, cur_val);
    RowDisplay disp = {shown, !is_word && fabs(cur_val - def_val) < step * 0.01, true, nullptr};
    char def_shown[48];
    snprintf(def_shown, sizeof def_shown, fmt, def_val);
    disp.def_text = def_shown;
    disp.frac = (float)((cur_val - lo) / (hi - lo));

    int act = draw_catalog_row(key, label, desc, disp);
    if (act == ROW_ACT_NONE) return false;

    int mult = (g_ui.repeat_fast && (hi - lo) > 40.0f * step) ? 10 : 1;
    double next_val = act == ROW_ACT_DRAG
                          ? lo + round((hi - lo) * g_host.drag / step) * step
                          : round(cur_val / step) * step + (act == ROW_ACT_PRESS ? step : act * step * mult);
    if (act == ROW_ACT_PRESS && next_val > hi + step * 0.01) next_val = lo;
    if (next_val < lo) next_val = lo;
    if (next_val > hi) next_val = hi;

    if (next_val >= hi - step * 0.01) {
        if (is_word) return false;
        write_cfg_value(key, word);
        return true;
    }
    if (!is_word && fabs(next_val - cur_val) < step * 0.01) return false;

    char buf[32];
    snprintf(buf, sizeof buf, "%d", (int)lround(next_val));
    write_cfg_value(key, buf);
    return true;
}

// ---- Three-column binding rows ----

static void draw_fitted_text(ImDrawList *dl, float x0, float x1, float y, float h, ImU32 col, const char *txt,
                             bool center) {
    ImFont *font = ImGui::GetFont();
    float fs = ImGui::GetFontSize();
    float avail_w = x1 - x0;
    float tw = font->CalcTextSizeA(fs, FLT_MAX, 0.0f, txt).x;
    if (tw > avail_w) {
        fs = fmaxf(fs * avail_w / tw, fs * 0.65f);
        tw = font->CalcTextSizeA(fs, FLT_MAX, 0.0f, txt).x;
    }
    float tx = (center && tw < avail_w) ? x0 + (avail_w - tw) * 0.5f : x0;
    ImVec4 clip(x0, y, x1, y + h);
    dl->AddText(font, fs, ImVec2(tx, y + (h - fs) * 0.5f), col, txt, nullptr, 0.0f, &clip);
}

static void compute_bind_grid(float origin_x, float total_w, float col_x[3], float *col_w) {
    float label_w = floorf(total_w * 0.34f);
    float gap = floorf(8.0f * g_ui.scale);
    *col_w = floorf((total_w - label_w - gap * 3.0f) / 3.0f);
    for (int i = 0; i < 3; i++) col_x[i] = origin_x + label_w + gap + (float)i * (*col_w + gap);
}

void opt_bind_header(UiTextId c0, UiTextId c1, UiTextId c2) {
    if (g_cap.fn || !g_host.on || !host_text()) return;
    ImVec2 pos = ImGui::GetCursorScreenPos();
    float total_w = ImGui::GetContentRegionAvail().x;
    float col_x[3], col_w;
    compute_bind_grid(pos.x, total_w, col_x, &col_w);
    const float fs = ImGui::GetFontSize() * 0.80f;
    const UiTextId cols[3] = {c0, c1, c2};
    ImFont *font = ImGui::GetFont();
    const RowTheme theme = query_row_theme();
    for (int i = 0; i < 3; i++) {
        const char *txt = menu_text(cols[i]);
        float tw = font->CalcTextSizeA(fs, FLT_MAX, 0.0f, txt).x;
        ImGui::GetWindowDrawList()->AddText(font, fs, ImVec2(col_x[i] + (col_w - tw) * 0.5f, pos.y), theme.muted_fg,
                                            txt);
    }
    ImGui::Dummy(ImVec2(total_w, fs * 1.2f));
}

int opt_bind_row(const char *key, const char *label, UiTextId desc, const char *const cells[3], const bool enabled[3],
                 const char *note) {
    if (g_cap.fn) {
        char cell_key[96];
        snprintf(cell_key, sizeof cell_key, "%s#0", key);
        g_cap.fn(g_cap.ctx, cell_key, label, menu_text(desc), g_cap.group, cells[0], nullptr);
        return -1;
    }
    {
        char cell_key[96];
        snprintf(cell_key, sizeof cell_key, "%s#0", key);
        if (host_skips(cell_key)) return -1;
    }
    const RowTheme theme = query_row_theme();
    ImGui::PushID(key);
    ImVec2 pos = ImGui::GetCursorScreenPos();
    const float fs = ImGui::GetFontSize();
    const float total_w = ImGui::GetContentRegionAvail().x;
    const float row_h = floorf(fs * 1.9f);
    float col_x[3], col_w;
    compute_bind_grid(pos.x, total_w, col_x, &col_w);

    ImDrawList *dl = ImGui::GetWindowDrawList();
    const float rad = 7.0f * g_ui.scale;
    const float cell_pad = 6.0f * g_ui.scale;
    draw_fitted_text(dl, pos.x + 16.0f * g_ui.scale, col_x[0] - fs * 0.3f, pos.y, row_h, theme.label_fg, label, false);

    int outcome = -1;
    bool any_foc = false, any_hov = false;
    for (int i = 0; i < 3; i++) {
        ImVec2 tl(col_x[i], pos.y);
        ImVec2 br(col_x[i] + col_w, pos.y + row_h);
        const char *cell_txt = (cells[i] && cells[i][0]) ? cells[i] : "-";
        if (!enabled[i]) {
            dl->AddRect(tl, br, theme.cell_disabled, rad);
            draw_fitted_text(dl, tl.x + cell_pad, br.x - cell_pad, tl.y, row_h, theme.disabled_fg, cell_txt, true);
            continue;
        }
        ImGui::SetCursorScreenPos(tl);
        ImGui::PushID(i);
        ImGui::PushStyleColor(ImGuiCol_NavCursor, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
        bool clicked = ImGui::InvisibleButton("##bind_cell", ImVec2(col_w, row_h), ImGuiButtonFlags_EnableNav);
        ImGui::PopStyleColor();

        char cell_key[80];
        snprintf(cell_key, sizeof cell_key, "%s#%d", key, i);
        apply_focus_if_targeted(cell_key);
        if (ImGui::IsItemFocused()) snprintf(g_ui.last_focused_key, sizeof g_ui.last_focused_key, "%s", cell_key);

        bool hov = ImGui::IsItemHovered();
        bool foc = ImGui::IsItemFocused() && ImGui::GetCurrentContext()->NavCursorVisible;
        any_foc |= foc;
        any_hov |= hov;
        if (clicked) outcome = i;
        if (foc && (ImGui::IsKeyPressed(ImGuiKey_Delete, false) || ImGui::IsKeyPressed(ImGuiKey_Backspace, false) ||
                    ImGui::IsKeyPressed(ImGuiKey_GamepadFaceUp, false))) {
            outcome = 10 + i;
        }
        dl->AddRectFilled(tl, br, foc ? theme.fill_focus : hov ? theme.fill_hover : theme.fill_idle, rad);
        dl->AddRect(tl, br, (hov || foc) ? theme.accent : theme.stroke_idle, rad, 0,
                    foc ? 2.2f : hov ? 1.8f : 1.0f);
        draw_fitted_text(dl, tl.x + cell_pad, br.x - cell_pad, tl.y, row_h, theme.value_active, cell_txt, true);
        ImGui::PopID();
    }

    char full_key[64];
    snprintf(full_key, sizeof full_key, "TOTK_%s", key);
    RowDisplay disp = {cells[0] ? cells[0] : "", true, false, note};
    if (any_foc) host_desc(g_ui.desc_focus, full_key, label, menu_text(desc), disp, nullptr, nullptr, nullptr, false);
    if (any_hov) host_desc(g_ui.desc_hover, full_key, label, menu_text(desc), disp, nullptr, nullptr, nullptr, false);
    if (!g_ui.desc_first.key[0]) host_desc(g_ui.desc_first, full_key, label, menu_text(desc), disp, nullptr, nullptr, nullptr, false);

    ImGui::SetCursorScreenPos(pos);
    ImGui::Dummy(ImVec2(total_w, row_h));
    ImGui::PopID();
    return outcome;
}

// ---- One-line rows, groups and description ----

static const char *g_words[7] = {"Shown", "Hidden", "More", "Less", "Set back", "Default: %s", ""};

void opt_host_words(const char *shown, const char *hidden, const char *more, const char *less, const char *set_back,
                    const char *def_is, const char *restart) {
    const char *in[7] = {shown, hidden, more, less, set_back, def_is, restart};
    for (int i = 0; i < 7; i++) g_words[i] = in[i];
}

const char *opt_host_word(int hidden) { return g_words[hidden ? 1 : 0]; }

void opt_host_begin(const char *id, float scale, ImVec2 size) {
    g_ui.scale = scale;
    g_ui.claim_first_focus = g_ui.want_first_focus;
    g_ui.want_first_focus = false;
    if (g_ui.claim_first_focus) ImGui::NavMoveRequestCancel();
    g_ui.desc_hover = {};
    g_ui.desc_focus = {};
    g_ui.desc_first = {};
    if (strcmp(g_ui.desc_page, id)) {
        g_ui.desc_visible = {};
        g_host.more = false;
        snprintf(g_ui.desc_page, sizeof g_ui.desc_page, "%s", id);
    }
    ImGui::PushID(id);
    ImGui::BeginChild("##rows", size, ImGuiChildFlags_NavFlattened);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, 0.0f));
    g_host.on = true;
    g_host.rule = nullptr;
}

void opt_host_rule(OptRuleFn rule, void *ctx) {
    g_host.rule = rule;
    g_host.ctx = ctx;
}

void opt_host_end(void) {
    g_host.on = false;
    g_host.rule = nullptr;
    ImGui::PopStyleVar();
    ImGui::EndChild();
    ImGui::PopID();
    char was[64];
    snprintf(was, sizeof was, "%s", g_ui.desc_visible.key);
    if (g_ui.desc_hover.key[0]) g_ui.desc_visible = g_ui.desc_hover;
    else if (g_ui.desc_focus.key[0]) g_ui.desc_visible = g_ui.desc_focus;
    else if (!g_ui.desc_visible.key[0] || g_ui.desc_follow_first) g_ui.desc_visible = g_ui.desc_first;
    g_ui.desc_follow_first = false;
    if (strcmp(was, g_ui.desc_visible.key)) g_host.more = false;   // another row: one sentence again
}

void opt_host_heading(const char *title) {
    const float u = 1.5f * g_ui.scale;
    const bool top = ImGui::GetCursorPosY() < 2.0f * u;
    ImGui::Dummy(ImVec2(0.0f, (top ? 6.0f : 16.0f) * u));
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 12.0f * u);
    ImGui::SetWindowFontScale(0.82f);
    ImGui::TextDisabled("%s", title);
    ImGui::SetWindowFontScale(1.0f);
    ImGui::Dummy(ImVec2(0.0f, 4.0f * u));
}

bool opt_host_fold(const char *id, const char *title, const char *note, bool open) {
    RowDisplay disp = {note, true, false, nullptr};
    disp.fold = open ? 2 : 1;
    int act = draw_host_row(id, title, "", disp, false, nullptr, nullptr);
    return act == ROW_ACT_PRESS || (act == ROW_ACT_NEXT && !open) || (act == ROW_ACT_PREV && open);
}

static void host_desc(DescEntry &d, const char *key, const char *label, const char *desc, const RowDisplay &disp,
                      const CfgMeta *meta, const char *disabled, const char *long_body, bool changed) {
    snprintf(d.body, sizeof d.body, "%s", desc ? desc : "");
    d.long_body = long_body;
    d.cost_line = gfx_cost_note(key);
    snprintf(d.key, sizeof d.key, "%s", key);
    snprintf(d.title, sizeof d.title, "%s", label);
    snprintf(d.value, sizeof d.value, "%s", disp.value ? disp.value : "");
    if (disabled) snprintf(d.note, sizeof d.note, "%s", disabled);
    else if (cfg_from_env(key)) snprintf(d.note, sizeof d.note, "%s %s", menu_text(UI_MENU_SET_BY_ENV), key);
    else if (cfg_overlaid(key)) snprintf(d.note, sizeof d.note, "%s", menu_text(UI_MENU_LOOK_OVERLAID));
    else snprintf(d.note, sizeof d.note, "%s", disp.sub_note ? disp.sub_note : "");
    snprintf(d.def_text, sizeof d.def_text, "%s", !changed ? "" : disp.def_text ? disp.def_text : meta->def);
    d.restart = meta && !meta->live && !disabled;
}

// One line: the name, and the value at the right. Only the row under the cursor or the mouse carries the arrows and a
// slider's track, a gold dot marks a setting the player changed, and everything else is in the description.
static int draw_host_row(const char *key, const char *label, const char *desc, const RowDisplay &disp, bool movable,
                         const char *disabled, const char *long_body) {
    const CfgMeta *meta = cfg_meta(key);
    const bool locked = disabled != nullptr || cfg_from_env(key) != 0;
    const float u = 1.5f * g_ui.scale, fs = ImGui::GetFontSize();
    const float row_w = ImGui::GetContentRegionAvail().x, row_h = floorf(38.0f * u);
    const ImVec2 pos = ImGui::GetCursorScreenPos(), br(pos.x + row_w, pos.y + row_h);

    ImGui::PushID(key);
    ImGui::PushStyleColor(ImGuiCol_NavCursor, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
    bool pressed = ImGui::InvisibleButton("##opt_row", ImVec2(row_w, row_h), ImGuiButtonFlags_EnableNav);
    ImGui::PopStyleColor();
    const ImGuiID row_id = ImGui::GetItemID();
    const bool held = ImGui::IsItemActive();
    apply_focus_if_targeted(key);
    const bool nav_here = ImGui::IsItemFocused();
    if (nav_here) snprintf(g_ui.last_focused_key, sizeof g_ui.last_focused_key, "%s", key);
    const bool hovered = ImGui::IsItemHovered();
    const bool focused = nav_here && ImGui::GetCurrentContext()->NavCursorVisible;
    const bool changed = meta && !disp.is_default && !locked;
    // a list opened from this row keeps the row lit, as its own cursor is in the list
    const bool lit = focused || (g_ui.drawer.open && !strcmp(g_ui.drawer.key, key));

    int action = (pressed && !locked) ? ROW_ACT_PRESS : ROW_ACT_NONE;
    g_ui.repeat_fast = false;
    const bool typing = g_ui.editor.active_id[0] != 0;
    if (focused) {
        static const ImGuiKey mine[] = {ImGuiKey_GamepadDpadLeft, ImGuiKey_GamepadDpadRight, ImGuiKey_LeftArrow,
                                        ImGuiKey_RightArrow, ImGuiKey_GamepadFaceLeft, ImGuiKey_GamepadFaceUp};
        for (ImGuiKey k : mine) ImGui::SetKeyOwner(k, row_id);
        for (int i = 0; i < 4; i++)
            if (ImGui::GetKeyData(mine[i])->DownDuration > 1.0f) g_ui.repeat_fast = true;
        if (!locked) {
            if (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadLeft) || ImGui::IsKeyPressed(ImGuiKey_LeftArrow))
                action = ROW_ACT_PREV;
            if (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight) || ImGui::IsKeyPressed(ImGuiKey_RightArrow))
                action = ROW_ACT_NEXT;
        }
        const bool face_x = ImGui::IsKeyPressed(ImGuiKey_GamepadFaceLeft, false);
        const bool face_y = ImGui::IsKeyPressed(ImGuiKey_GamepadFaceUp, false);
        if (movable) {
            const bool ctrl = ImGui::GetIO().KeyCtrl;
            if (face_y || (ctrl && ImGui::IsKeyPressed(ImGuiKey_UpArrow))) action = ROW_ACT_MOVE_UP;
            if (face_x || (ctrl && ImGui::IsKeyPressed(ImGuiKey_DownArrow))) action = ROW_ACT_MOVE_DN;
        } else if (!typing) {
            if (face_y || ImGui::IsKeyPressed(ImGuiKey_Y, false)) {   // the library also reads this button as a press
                g_host.more = !g_host.more;
                action = ROW_ACT_NONE;
            }
            if (face_x || ImGui::IsKeyPressed(ImGuiKey_X, false)) {
                action = ROW_ACT_NONE;
                if (changed) snprintf(g_host.reset_key, sizeof g_host.reset_key, "%s", key);
            }
        }
    }
    if (g_host.reset_key[0] && !strcmp(g_host.reset_key, key)) {
        g_host.reset_key[0] = 0;
        if (changed) {
            write_cfg_value(key, "");
            snprintf(g_ui.drawer.changed_key, sizeof g_ui.drawer.changed_key, "%s", key);   // its page's change handler runs
        }
        action = ROW_ACT_NONE;
    }

    if (focused) host_desc(g_ui.desc_focus, key, label, desc, disp, meta, disabled, long_body, changed);
    if (hovered) host_desc(g_ui.desc_hover, key, label, desc, disp, meta, disabled, long_body, changed);
    if (!g_ui.desc_first.key[0]) host_desc(g_ui.desc_first, key, label, desc, disp, meta, disabled, long_body, changed);

    const RowTheme theme = query_row_theme();
    const ImGuiStyle &st = ImGui::GetStyle();
    const ImU32 fg = ImGui::GetColorU32(st.Colors[ImGuiCol_Text]), quiet = ImGui::GetColorU32(st.Colors[ImGuiCol_TextDisabled]);
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImFont *font = ImGui::GetFont();
    const float rad = 6.0f * u, mid = pos.y + row_h * 0.5f, ty = floorf(mid - fs * 0.5f);
    if (lit) dl->AddRectFilled(pos, br, ImGui::GetColorU32(st.Colors[ImGuiCol_TabSelected]), rad);
    else if (hovered) dl->AddRectFilled(pos, br, theme.fill_hover, rad);
    if (changed) dl->AddCircleFilled(ImVec2(pos.x + 5.0f * u, mid), 2.6f * u, ImGui::GetColorU32(st.Colors[ImGuiCol_TabSelectedOverline]));

    float right = br.x - 4.0f * u;
    const float slot = 24.0f * u, aw = 7.0f * u;
    const bool arrows = disp.show_stepper && disp.value[0] && !locked;
    const bool live = (lit || hovered) && !locked;
    auto arrow = [&](float cx, int dir) {
        const float d = dir * aw * 0.5f;
        dl->AddTriangleFilled(ImVec2(cx + d, mid), ImVec2(cx - d, mid - aw * 0.72f), ImVec2(cx - d, mid + aw * 0.72f), fg);
    };
    const float mx = ImGui::GetIO().MousePos.x;
    if (disp.fold) {
        const float cx = right - slot * 0.5f, d = disp.fold == 1 ? aw * 0.5f : -aw * 0.5f;
        dl->AddTriangleFilled(ImVec2(cx, mid + d), ImVec2(cx - aw * 0.72f, mid - d), ImVec2(cx + aw * 0.72f, mid - d), lit ? fg : quiet);
    } else if (arrows && live) {
        arrow(right - slot * 0.5f, 1);
        if (pressed && mx >= right - slot) action = ROW_ACT_NEXT;
    }
    if (movable && live) {   // the load order: one arrow up, one down
        const float cx = right - slot * 0.5f, dy = 3.0f * u;
        dl->AddTriangleFilled(ImVec2(cx, mid - dy - aw * 0.8f), ImVec2(cx - aw * 0.6f, mid - dy), ImVec2(cx + aw * 0.6f, mid - dy), fg);
        dl->AddTriangleFilled(ImVec2(cx, mid + dy + aw * 0.8f), ImVec2(cx - aw * 0.6f, mid + dy), ImVec2(cx + aw * 0.6f, mid + dy), fg);
        if (pressed && mx >= right - slot) action = ImGui::GetIO().MousePos.y < mid ? ROW_ACT_MOVE_UP : ROW_ACT_MOVE_DN;
    }
    right -= slot;
    if (disp.has_swatch) {
        const float sw = 18.0f * u;
        dl->AddRectFilled(ImVec2(right - sw, mid - sw * 0.5f), ImVec2(right, mid + sw * 0.5f), disp.swatch, 3.0f * u);
        dl->AddRect(ImVec2(right - sw, mid - sw * 0.5f), ImVec2(right, mid + sw * 0.5f), theme.stroke_idle, 3.0f * u);
        right -= sw + 8.0f * u;
    }
    const float left = pos.x + (g_host.flags & OPT_INDENT ? 30.0f : 12.0f) * u;
    const ImU32 off = lit ? (fg & 0x00FFFFFFu) | 0xA0000000u : theme.disabled_fg;   // readable on the cursor's colour too
    if (disp.value[0]) {
        const float room = (right - left) * 0.62f, rest = right - left - ImGui::CalcTextSize(label).x - 20.0f * u;
        const float vw = fminf(ImGui::CalcTextSize(disp.value).x, fmaxf(room, rest));
        const ImU32 vcol = locked ? off : lit || changed ? fg : quiet;
        if (typing && !strcmp(g_ui.editor.active_id, key)) {   // the box the value is typed into
            const ImVec2 a(right - fmaxf(vw, 72.0f * u) - 8.0f * u, pos.y + 5.0f * u), b(right + 8.0f * u, br.y - 5.0f * u);
            dl->AddRectFilled(a, b, ImGui::GetColorU32(st.Colors[ImGuiCol_WindowBg]), 4.0f * u);
            dl->AddRect(a, b, fg, 4.0f * u, 0, 1.5f * u);
        }
        draw_fitted_label(dl, font, fs, right - vw, ty, right + 1.0f, vcol, disp.value);
        right -= vw;
        if (arrows && live) {
            arrow(right - slot * 0.5f, -1);
            if (pressed && mx >= right - slot && mx < right) action = ROW_ACT_PREV;
        }
        if (arrows) right -= slot;
        if (disp.frac >= 0.0f && live) {   // a slider's track: click or drag on it
            const float w = 64.0f * u, x0 = right - 4.0f * u - w, h = 2.0f * u, f = disp.frac > 1.0f ? 1.0f : disp.frac;
            dl->AddRectFilled(ImVec2(x0, mid - h), ImVec2(x0 + w, mid + h), (fg & 0x00FFFFFFu) | 0x40000000u, h);
            dl->AddRectFilled(ImVec2(x0, mid - h), ImVec2(x0 + w * f, mid + h), fg, h);
            static ImGuiID dragging;
            const bool over = mx >= x0 - 6.0f * u && mx <= x0 + w + 6.0f * u;
            if (ImGui::IsMouseClicked(0) && hovered && over) dragging = row_id;
            if (dragging == row_id) {
                if (held) {
                    g_host.drag = (mx - x0) / w;
                    g_host.drag = g_host.drag < 0.0f ? 0.0f : g_host.drag > 1.0f ? 1.0f : g_host.drag;
                    action = ROW_ACT_DRAG;
                } else {
                    dragging = 0;
                    action = ROW_ACT_NONE;
                }
            }
            right = x0;
        }
    }
    draw_fitted_label(dl, font, fs, left, ty, right - 8.0f * u, locked ? off : disp.fold && !lit ? quiet : fg, label);
    if (lit) g_host.pop_at = ImVec2(ImGui::GetWindowPos().x + ImGui::GetWindowWidth(), pos.y);
    ImGui::PopID();
    return locked ? ROW_ACT_NONE : action;
}

float opt_host_desc_height(void) { return (g_host.more ? 300.0f : 118.0f) * 1.5f * g_ui.scale; }

// Where a text's first sentence ends: a full stop before a space and a capital or digit, or a line break.
static const char *first_sentence(const char *t) {
    for (const char *p = t; *p; p++) {
        if (*p == '\n') return p;
        if (!strncmp(p, "\xE3\x80\x82", 3)) return p[3] ? p + 3 : p + strlen(p);   // the Chinese and Japanese full stop
        if ((*p == '.' || *p == '!' || *p == '?') && p[1] == ' ' && p - t > 12 && !(p[2] >= 'a' && p[2] <= 'z'))
            return p + 1;
    }
    return t + strlen(t);
}

void opt_host_desc(ImVec2 size) {
    const DescEntry &d = g_ui.desc_visible;
    const float u = 1.5f * g_ui.scale;
    const RowTheme theme = query_row_theme();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f * u, 10.0f * u));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(14.0f * u, 5.0f * u));
    ImGui::BeginChild("##desc", size, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoNav);
    const ImVec2 at = ImGui::GetWindowPos();
    ImGui::GetWindowDrawList()->AddLine(at, ImVec2(at.x + size.x - 12.0f * u, at.y), theme.stroke_idle, 1.0f);
    ImGui::SetWindowFontScale(0.9f);
    ImGui::PushTextWrapPos(0.0f);
    const char *text = d.body, *end = first_sentence(text), *rest = end;
    while (*rest == ' ' || *rest == '\n') rest++;
    const bool has_more = *rest || d.long_body || d.cost_line;
    if (d.long_body && g_host.more) {
        ImGui::TextUnformatted(d.long_body);
    } else {
        ImGui::TextUnformatted(text, end);
        if (g_host.more && *rest) ImGui::TextUnformatted(rest);
        if (g_host.more && d.cost_line) ImGui::TextDisabled("%s", d.cost_line);
    }
    if (d.note[0]) ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(theme.badge_fg), "%s", d.note);
    ImGui::PopTextWrapPos();
    // the quiet last line: the default and how to get back to it, the restart, and the rest of the text
    bool any = false;
    auto link = [&](const char *label) {
        if (any) ImGui::SameLine();
        any = true;
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_Text]);
        ImGui::TextUnformatted(label);
        ImGui::PopStyleColor();
        const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
        ImGui::GetWindowDrawList()->AddLine(ImVec2(a.x, b.y), b, ImGui::GetColorU32(ImGuiCol_TextDisabled), 1.0f);
        if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        return ImGui::IsItemClicked();
    };
    if (d.def_text[0]) {
        ImGui::TextDisabled(g_words[5], d.def_text);
        any = true;
        if (link(g_words[4])) snprintf(g_host.reset_key, sizeof g_host.reset_key, "%s", d.key);
    }
    if (d.restart) {
        if (any) ImGui::SameLine();
        any = true;
        ImGui::TextDisabled("%s", g_words[6]);
    }
    if (has_more && link(g_words[g_host.more ? 3 : 2])) g_host.more = !g_host.more;
    ImGui::SetWindowFontScale(1.0f);
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
}

void opt_host_choices(void) {
    DrawerState &d = g_ui.drawer;
    if (!d.open) return;
    if (g_host.pop_new) {
        ImGui::OpenPopup("##choices");
        g_host.pop_new = false;
    }
    const float u = 1.5f * g_ui.scale, line = ImGui::GetTextLineHeight() + 12.0f * u;
    const ImVec2 disp = ImGui::GetIO().DisplaySize;
    float w = 180.0f * u;
    for (int i = 0; i < d.count; i++) w = fmaxf(w, ImGui::CalcTextSize(d.labels[i]).x + 48.0f * u);
    const float h = fminf(line * d.count + 20.0f * u, disp.y * 0.72f);
    float y = g_host.pop_at.y - 8.0f * u - fminf(line * d.current, h * 0.5f);
    y = fmaxf(64.0f * u, fminf(y, disp.y - h - 52.0f * u));
    ImGui::SetNextWindowPos(ImVec2(fminf(g_host.pop_at.x + 8.0f * u, disp.x - w - 8.0f * u), y), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(w, h), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f * u, 10.0f * u));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8.0f * u, 12.0f * u));
    if (ImGui::BeginPopup("##choices", ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings)) {
        render_choice_drawer();
        if (!d.open) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    } else {   // Esc, B or a click beside it closed the list
        d.open = false;
        d.close_frame = ImGui::GetFrameCount();
    }
    ImGui::PopStyleVar(2);
}

bool opt_host_typable(void) { return ImGui::GetFrameCount() - g_host.typable_frame <= 1 && !opt_entry_active(); }

void opt_host_current(const char **name, const char **value) {
    *name = g_ui.desc_visible.title;
    *value = g_ui.desc_visible.value;
}
