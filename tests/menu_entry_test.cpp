// Typing a value into a settings row (runtime/ui/option_rows.cpp), with the real rows and Dear ImGui and no window. The
// menu also runs every row function without drawing (opt_capture) to keep its search index, at least twice a second:
// that run must neither end an entry nor take its keys. Built and run by tests/menu_entry_test.py.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <map>
#include <string>

#include "imgui.h"
#include "imgui_internal.h"
#include "ui/option_rows.h"

extern "C" {
#include "cfg.h"
#include "platform/platform.h"
}

static std::map<std::string, std::string> g_cfg;
static const CfgMeta kMetas[] = {{"TOTK_FPS_LIMIT", "60", nullptr, 1}, {"TOTK_VOLUME", "100", nullptr, 1},
                                 {"TOTK_SHARP", "1", nullptr, 1}};

extern "C" {
const CfgMeta *cfg_meta(const char *key) {
    for (const CfgMeta &m : kMetas)
        if (!strcmp(m.key, key)) return &m;
    return nullptr;
}
const char *cfg_get(const char *key) {
    auto it = g_cfg.find(key);
    return it == g_cfg.end() ? nullptr : it->second.c_str();
}
const char *cfg_value(const char *key) {
    if (const char *v = cfg_get(key)) return v;
    const CfgMeta *m = cfg_meta(key);
    return m ? m->def : "";
}
double cfg_double(const char *key) { return atof(cfg_value(key)); }
int cfg_int(const char *key) { return atoi(cfg_value(key)); }
int cfg_bool(const char *key) { return strcmp(cfg_value(key), "0") != 0; }
// The player's own values, which the menu shows (ui/own_cfg.h): here nothing is laid over them
const char *cfg_stored(const char *key) { return cfg_value(key); }
int cfg_stored_int(const char *key) { return cfg_int(key); }
double cfg_stored_double(const char *key) { return cfg_double(key); }
int cfg_stored_bool(const char *key) { return cfg_bool(key); }
int cfg_overlaid(const char *) { return 0; }
void cfg_set(const char *key, const char *value) { g_cfg[key] = value; }
int cfg_reset(const char *const *keys, int n) {
    for (int i = 0; i < n; i++) g_cfg.erase(keys[i]);
    return n;
}
int cfg_from_env(const char *) { return 0; }
int cfg_save(void) { return 1; }
const char *menu_text(UiTextId) { return "text"; }
int menu_palette_parse(const char *, uint32_t *) { return 0; }
uint64_t plat_now_ns(void) { return 1; }
void rt_log(const char *, ...) {}
}

static int g_failed, g_checks;
#define CHECK(x) (g_checks++, (x) ? (void)0 : (void)(g_failed++, printf("line %d: %s\n", __LINE__, #x)))

static int g_page;             // the page shown: 0 has the rows, 1 has another one
static std::string g_typed;    // what the size row got
static ImVec2 g_fps_row;       // the middle of the fps row, for the mouse

static void rows(void) {
    opt_begin("##rows_fn", 1.0f);
    opt_number_entry("##fps", "TOTK_FPS_LIMIT", (UiTextId)0, (UiTextId)0, 30, 240, cfg_int("TOTK_FPS_LIMIT"));
    if (!opt_capturing() && ImGui::GetItemRectSize().y > 1 && !g_page)
        g_fps_row = ImVec2((ImGui::GetItemRectMin().x + ImGui::GetItemRectMax().x) * 0.5f,
                           (ImGui::GetItemRectMin().y + ImGui::GetItemRectMax().y) * 0.5f);
    opt_slider("TOTK_VOLUME", (UiTextId)0, 0, 100, (UiTextId)0);
    opt_slider("TOTK_SHARP", (UiTextId)0, 0.1f, 3, (UiTextId)0, 0.1f, "%.1f");
    char out[72];
    if (opt_typed_row("##size", (UiTextId)0, (UiTextId)0, "", "x", out, sizeof out)) g_typed = out;
    opt_button("##other", (UiTextId)0, (UiTextId)0);
    opt_end();
}

static int rule(void *, const char *key, const char **) {
    if (!key) return OPT_SKIP;
    return !strcmp(key, "##other") == (g_page == 1) ? OPT_SHOW : OPT_SKIP;
}

static void none(void *, const char *, const char *, const char *, const char *, const char *, const char *) {}

static void frame(void) {
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(ImVec2(800, 600));
    ImGui::Begin("##menu", nullptr, ImGuiWindowFlags_NoDecoration);
    opt_capture(none, nullptr);
    rows();
    opt_capture(nullptr, nullptr);
    opt_host_begin(g_page ? "##b" : "##a", 1.0f, ImVec2(780, 400));
    opt_host_rule(rule, nullptr);
    rows();
    opt_host_rule(nullptr, nullptr);
    opt_host_end();
    ImGui::End();
    ImGui::Render();
}

static void key(ImGuiKey k) {
    ImGui::GetIO().AddKeyEvent(k, true);
    frame();
    ImGui::GetIO().AddKeyEvent(k, false);
    frame();
}

static void focus(const char *row) {
    opt_focus_key(row);
    frame();
    frame();
}

int main(void) {
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(800, 600);
    io.DeltaTime = 1.0f / 60;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    unsigned char *px;
    int w, h;
    io.Fonts->GetTexDataAsRGBA32(&px, &w, &h);
    opt_focus_first();
    frame();
    frame();

    // digits typed on the selected row
    focus("##fps");
    key(ImGuiKey_9);
    CHECK(opt_entry_active());
    for (int i = 0; i < 60; i++) frame();   // a second without a key
    CHECK(opt_entry_active());
    key(ImGuiKey_5);
    CHECK(!strcmp(cfg_value("TOTK_FPS_LIMIT"), "60"));   // nothing is set before Enter
    key(ImGuiKey_Enter);
    CHECK(!opt_entry_active());
    CHECK(!strcmp(cfg_value("TOTK_FPS_LIMIT"), "95"));

    // Enter starts it, Backspace takes a digit back, Enter sets it
    key(ImGuiKey_Enter);
    CHECK(opt_entry_active());
    key(ImGuiKey_7);
    key(ImGuiKey_8);
    key(ImGuiKey_Backspace);
    key(ImGuiKey_2);
    key(ImGuiKey_Enter);
    CHECK(!strcmp(cfg_value("TOTK_FPS_LIMIT"), "72"));

    // Esc leaves the value alone
    key(ImGuiKey_1);
    key(ImGuiKey_Escape);
    CHECK(!opt_entry_active());
    CHECK(ImGui::GetCurrentContext()->NavCursorVisible);   // and the cursor on its row
    CHECK(ImGui::GetCurrentContext()->NavId != 0);
    CHECK(!strcmp(opt_focused_key(), "##fps"));
    CHECK(!strcmp(cfg_value("TOTK_FPS_LIMIT"), "72"));

    // a slider and a row that takes text
    focus("TOTK_VOLUME");
    key(ImGuiKey_4);
    key(ImGuiKey_0);
    key(ImGuiKey_Enter);
    CHECK(!strcmp(cfg_value("TOTK_VOLUME"), "40"));
    focus("##size");
    key(ImGuiKey_8);
    key(ImGuiKey_X);
    key(ImGuiKey_6);
    key(ImGuiKey_Enter);
    CHECK(g_typed == "8x6");

    // the decimal sign may be a comma, and a value past the end stops at it
    focus("TOTK_SHARP");
    key(ImGuiKey_1);
    key(ImGuiKey_Comma);
    key(ImGuiKey_5);
    key(ImGuiKey_Enter);
    CHECK(!strcmp(cfg_value("TOTK_SHARP"), "1.5"));
    key(ImGuiKey_9);
    key(ImGuiKey_Enter);
    CHECK(!strcmp(cfg_value("TOTK_SHARP"), "3"));

    // a click starts it, and the mouse may move away while typing
    io.AddMousePosEvent(g_fps_row.x, g_fps_row.y);
    frame();
    io.AddMouseButtonEvent(0, true);
    frame();
    io.AddMouseButtonEvent(0, false);
    frame();
    CHECK(opt_entry_active());
    io.AddMousePosEvent(790, 590);
    frame();
    key(ImGuiKey_1);
    key(ImGuiKey_2);
    key(ImGuiKey_0);
    key(ImGuiKey_Enter);
    CHECK(!strcmp(cfg_value("TOTK_FPS_LIMIT"), "120"));

    // moving to another row sets the number, and turning to another page drops it
    focus("##fps");
    key(ImGuiKey_9);
    key(ImGuiKey_0);
    CHECK(opt_entry_active());
    key(ImGuiKey_DownArrow);
    CHECK(!opt_entry_active());
    CHECK(!strcmp(cfg_value("TOTK_FPS_LIMIT"), "90"));
    focus("##fps");
    key(ImGuiKey_3);
    g_page = 1;
    frame();
    frame();
    CHECK(!opt_entry_active());
    CHECK(!strcmp(cfg_value("TOTK_FPS_LIMIT"), "90"));

    ImGui::DestroyContext();
    printf("menu_entry_test: %d checks, %d failures\n", g_checks, g_failed);
    return g_failed != 0;
}
