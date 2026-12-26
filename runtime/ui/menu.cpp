
// The in-game menu core: Dear ImGui state, the event queue the window adapter fills, gamepad navigation, the Vulkan back
// end on our device and the menu's pages. Free of any window system (menu.h). ImGui runs on the present path only,
// under gfx_present.c's present lock; the event functions only queue.
//
// The Vulkan set-up follows LAS Recomp's runtime/nvn/vulkan/imgui_glue.cpp (https://github.com/peiikai/LASRecomp @
// da35b83a9611d046a9a681aae668d7085954d37f, MIT, Copyright (c) 2026 Peiikai): dynamic rendering into the swapchain
// image, an internal descriptor pool, vertex buffers rotated over more frames than are in flight.
//
// The look (the colour themes, the rounding and spacing, the tabs and pages of menu_dock.inc) is ours; the pages are
// rows of option_rows.cpp.
#include "wardrobe.h"
#include <atomic>
#include <algorithm>
#include <string>
#include <unordered_map>
#include <vector>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>   // the fonts folder listing (menu_font_list)
#else
#include <dirent.h>
#include <strings.h>
#endif

#include "imgui.h"
#include "imgui_internal.h"   // SetFocusID, NavCursorVisible
#include "backends/imgui_impl_vulkan.h"
// A private copy of stb_truetype, the parser Dear ImGui builds its font atlas with, to check a system font before the
// atlas gets it (font_usable). Its asserts only mark the font bad here.
static int g_font_bad;
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_assert(x) ((x) ? (void)0 : (void)(g_font_bad = 1))
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#include "imstb_truetype.h"
#pragma clang diagnostic pop
#include "menu_palette.h"   // the menu's custom colour palette (a C header, its own guards)
#include "ui/amiibo_page.h"
#include "ui/autobuild_page.h"
#include "ui/outfits_page.h"
#include "ui/actor_page.h"
#include "ui/armor_effects_ui.h"
#include "ui/game_hud.h"
#include "ui/layout_edit.h"
#include "ui_layout.h"
#include "ui/binds_page.h"
#include "ui/color_picker.h"
#include "ui/menu_bg.h"
#include "ui/menu_search.h"
#include "ui/option_rows.h"

extern "C" {
#include "amiibo.h"
#include "armor_dye.h"
#include "armor_preview.h"
#include "armor_sets.h"
#include "bench.h"
#include "bench_flight.h"
#include "cheats.h"
#include "update.h"
#include "companion.h"
#include "cfg.h"
#include "fx_bypass.h"
#include "first_person.h"
#include "ragdoll.h"
#include "teleport.h"
#include "true_pause.h"
#include "anim_player.h"
#include "zgw_play.h"
#include "inv_cam.h"
#include "fs.h"
#include "input.h"
#include "ov.h"
#include "ptbr_import.h"
#include "ui_text_user.h"
#include "input_map.h"
#include "coop_core.h"
#include "coop_chat.h"
#include "look_presets.h"
#include "shader_groups.h"
#include "vk_wlight.h"
#include "map_chests.h"
#include "menu_cam.h"
#include "mods.h"
#include "texpacks.h"
#include "native_cheats.h"
#include "perfmon.h"
#include "platform/platform.h"
#include "problem_report.h"
#include "screenshot.h"
#include "sysinfo.h"
#include "ui/menu.h"
#include "ui_text.h"
#include "vk_itemtype.h"
#include "vk_itempick.h"
#include "vk_matlayer.h"
#include "vk_prof.h"
// host.h and vk.h pull in cpu.h, which is C only: the functions the menu needs from them, as declared there.
void rt_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void vk_queue_lock(void);
void vk_queue_unlock(void);
int vk_exec_replay_workers(void);
int vk_hwrt_supported(void);
int vk_hwrt_xfb_enabled(void);
int vk_hwrt_preset_apply(const char *name);
const char *vk_hwrt_preset_current(void);
int vk_msaa_max_samples(void);
int vk_msaa_upscaler_blocked(void);
void res_sizes(unsigned out[2], unsigned scene[2]);
double frame_step_limit_hz(void);
int64_t frame_step_world_us(void);   // frame_rate.c: world time since the save loaded, -1 before
uint64_t gfx_presents_shown(void);   // gfx_present.c
int gfx_frame_gen_live(void);        // vk_backend.c
int gfx_picture_rect(float out[4]);  // gfx_present.c: the picture in the window, fractions x, y, w, h; 0 before one
extern const int rt_game_version;
extern const char rt_port_label[];
void cheats_frame(uint64_t frame);   // cheats.c
bool tab_cheats(float scale);        // ui/cheats_tab.cpp; true: restart into the rebuild
// audren.h pulls in cpu.h through host.h: the one call the Sound tab needs from it, as declared there.
enum { AUDIO_DEVICE_NAME_MAX = 256 };
int audio_output_devices(char (*names)[AUDIO_DEVICE_NAME_MAX], int max);
// Milestone 1 Colour Grading (vk_color_grade.c)
int vk_hdr_wanted(void);
int vk_hdr_active(void);
int vk_color_tonemap_matched(void);
int vk_color_alias_ready(void);
int vk_color_sdr10_active(void);
void vk_color_lut_reload(void);
int vk_color_lut_info(int *size, float dmin[3], float dmax[3], char *err, size_t err_cap);
int vk_color_lut_list(char names[][128], int max_names);
int vk_color_preset_list(char names[][128], int max_names);
int vk_color_preset_load(const char *name);
int vk_color_preset_save(const char *name);
int vk_color_preset_delete(const char *name);
void vk_color_copy_sdr_to_hdr(void);
void vk_color_reset_defaults(int hdr_profile);
void vk_color_apply_builtin_preset(const char *name, int hdr_profile);
int playtime_get(uint64_t *total_s, uint64_t *session_s);   // playtime.c
void vk_emitters_hotkey(void);     // vk_emitters.c: set down a particle emitter or take away the one at hand
void vk_emitters_clear(void);      // vk_emitters.c: take all of them away
int vk_emitters_count(void);       // vk_emitters.c: how many are placed
float vk_dof_measure_lock(void);   // vk_dof.c: focus distance := centre distance, mode manual; the distance, 0 none
bool amiibo_check_font_rebuild(void);  // ui/amiibo_page.cpp; check and clear font rebuild request
#include "ui/own_cfg.h"   // from here on cfg_value and its kin are the player's own values
extern "C" void autobuild_tick(void);   // autobuild.c
}

// Roboto Medium (Apache-2.0, ui/fonts/LICENSE-Roboto.txt) with Latin, Vietnamese and Cyrillic glyphs.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wc23-extensions"   // #embed in C++
static const unsigned char roboto_ttf[] = {
#embed "fonts/Roboto-Medium.ttf"
};
#pragma clang diagnostic pop

// ---- open state, any thread
static std::atomic<int> g_open;     // the menu is open
static std::atomic<int> g_reset;    // opened or closed since the last laid-out frame: drop stale input

// g_open, the input block and the log line change together under open_lock, so they cannot disagree when the window thread
// (F1, Esc), the polling thread (combo) and the present path (Continue, B) race.
static PlatMutex open_lock = PLAT_MUTEX_INIT;

// want 0 or 1 sets the state; -1 flips it. Returns the new state.
static int change_open(int want) {
    plat_mutex_lock(&open_lock);
    int open = want < 0 ? !g_open.load() : want;
    if (g_open.load() != open) {
        g_open.store(open);
        g_reset.store(1);
        input_menu(open);
        rt_log("menu: %s", open ? "open" : "closed");
    }
    plat_mutex_unlock(&open_lock);
    return open;
}

static void set_open(int open) { change_open(open); }

static int g_failed_flag();
extern "C" int menu_is_open(void) { return g_open.load(std::memory_order_relaxed); }
extern "C" int menu_takes_text(void) { return menu_is_open() || coop_chat_typing(); }
extern "C" void menu_toggle(void) {
    if (!g_failed_flag()) change_open(-1);
}

// ---- events from the window adapter, queued while the menu is open; the present path hands them to ImGui
enum { EV_KEY, EV_POS, EV_BUTTON, EV_WHEEL, EV_FOCUS, EV_CHAR, EV_CHAR16, EV_MAX = 256 };
struct Ev { int type, a, b; float x, y; };
static PlatMutex ev_lock = PLAT_MUTEX_INIT;
static Ev ev_q[EV_MAX];
static int ev_n;

static void push(Ev e) {
    if (!menu_is_open() && coop_chat_typing() < 2) return;
    plat_mutex_lock(&ev_lock);
    if (e.type == EV_POS && ev_n && ev_q[ev_n - 1].type == EV_POS) ev_q[ev_n - 1] = e;   // only the newest position
    else if (ev_n < EV_MAX) ev_q[ev_n++] = e;
    plat_mutex_unlock(&ev_lock);
}

extern "C" void menu_event_key(int key, int down) { push({EV_KEY, key, down, 0, 0}); }
extern "C" void menu_event_mouse_pos(float x, float y) { push({EV_POS, 0, 0, x, y}); }
extern "C" void menu_event_mouse_button(int button, int down) { push({EV_BUTTON, button, down, 0, 0}); }
extern "C" void menu_event_wheel(float dx, float dy) { push({EV_WHEEL, 0, 0, dx, dy}); }
extern "C" void menu_event_focus(int focused) { push({EV_FOCUS, focused, 0, 0, 0}); }
extern "C" void menu_event_char(unsigned c) { push({EV_CHAR, (int)c, 0, 0, 0}); }
extern "C" void menu_event_char16(unsigned u) { push({EV_CHAR16, (int)u, 0, 0, 0}); }

static void drain_events(ImGuiIO &io) {
    Ev q[EV_MAX];
    plat_mutex_lock(&ev_lock);
    int n = ev_n;
    for (int i = 0; i < n; i++) q[i] = ev_q[i];
    ev_n = 0;
    plat_mutex_unlock(&ev_lock);
    for (int i = 0; i < n; i++) {
        const Ev &e = q[i];
        switch (e.type) {
        case EV_KEY:
            io.AddKeyEvent((ImGuiKey)e.a, e.b != 0);
            // the modifier state ImGui reads (io.KeyCtrl, Ctrl+F, Ctrl+Up on a mod row) comes from its own keys
            if (e.a == ImGuiKey_LeftCtrl) io.AddKeyEvent(ImGuiMod_Ctrl, e.b != 0);
            if (e.a == ImGuiKey_LeftShift) io.AddKeyEvent(ImGuiMod_Shift, e.b != 0);
            break;
        case EV_CHAR: io.AddInputCharacter((unsigned)e.a); break;
        case EV_CHAR16: io.AddInputCharacterUTF16((ImWchar16)e.a); break;
        case EV_POS: io.AddMousePosEvent(e.x, e.y); break;
        case EV_BUTTON: io.AddMouseButtonEvent(e.a, e.b != 0); break;
        case EV_WHEEL: io.AddMouseWheelEvent(e.x, e.y); break;
        case EV_FOCUS: io.AddFocusEvent(e.a != 0); break;
        }
    }
}

// ---- gamepad navigation: the Switch buttons of our SDL3 gamepad to ImGui's gamepad keys. Nintendo layout: A (east)
// activates, B (south) cancels.
static const struct { int bit; ImGuiKey key; } pad_keys[] = {
    {B_A, ImGuiKey_GamepadFaceDown}, {B_B, ImGuiKey_GamepadFaceRight}, {B_X, ImGuiKey_GamepadFaceUp},
    {B_Y, ImGuiKey_GamepadFaceLeft}, {B_L, ImGuiKey_GamepadL1}, {B_R, ImGuiKey_GamepadR1},
    {B_ZL, ImGuiKey_GamepadL2}, {B_ZR, ImGuiKey_GamepadR2}, {B_LEFT, ImGuiKey_GamepadDpadLeft},
    {B_UP, ImGuiKey_GamepadDpadUp}, {B_RIGHT, ImGuiKey_GamepadDpadRight}, {B_DOWN, ImGuiKey_GamepadDpadDown},
    {B_STICK_R, ImGuiKey_GamepadR3},
};
static uint64_t pad_prev;   // buttons at the last frame; a button held when the menu opened counts once released
static int stick_dir = -1;  // the D-pad button the left stick holds, -1 none

// The left stick moves the cursor as the D-pad does (ImGui's own stick handling only scrolls the page): past half way
// it holds the D-pad direction of its larger axis, kept until that axis falls under 0.35; ImGui repeats a held one.
static int stick_to_dpad(int32_t lx, int32_t ly) {
    float x = lx / 32767.0f, y = ly / 32767.0f;   // y up
    float along = stick_dir == B_LEFT ? -x : stick_dir == B_RIGHT ? x : stick_dir == B_UP ? y : stick_dir == B_DOWN ? -y : 0;
    if (stick_dir >= 0 && along > 0.35f) return stick_dir;
    if (fmaxf(fabsf(x), fabsf(y)) < 0.5f) return -1;
    return fabsf(x) > fabsf(y) ? (x < 0 ? B_LEFT : B_RIGHT) : (y > 0 ? B_UP : B_DOWN);
}

static void pad_events(ImGuiIO &io, int reset) {
    uint64_t b;
    int32_t lx, ly;
    int have = input_pad_read(&b, &lx, &ly);
    if (have) io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
    else io.BackendFlags &= ~ImGuiBackendFlags_HasGamepad;
    stick_dir = stick_to_dpad(lx, ly);
    if (stick_dir >= 0) b |= 1ull << stick_dir;
    if (reset) {
        pad_prev = b;
        return;
    }
    for (const auto &k : pad_keys) {
        uint64_t m = 1ull << k.bit;
        if ((b ^ pad_prev) & m) io.AddKeyEvent(k.key, (b & m) != 0);
    }
    pad_prev = b;
}

// ---- ImGui and its Vulkan back end (present path)
static int g_ctx_ok;              // context made
static std::atomic<int> g_failed; // set-up failed for good (the menu stays closed)
static int g_failed_flag() { return g_failed.load(std::memory_order_relaxed); }
static int g_vk_ok;               // back end initialised for g_vk_fmt
static VkFormat g_vk_fmt;
static float g_font_scale;        // the scale of the uploaded font atlas; 0 when none is uploaded
static char g_font_lang[16];      // the menu language whose system font the atlas merged first (menu_text_lang)
static char g_font_file[128];     // the TOTK_MENU_FONT the atlas was last built for ("" the built-in Roboto)
static float g_style_scale;       // the scale the style was last sized for
static int g_style_theme = -1;    // the palette index g_base_style holds
static unsigned g_style_cfg_ver;  // the cfg_version the style was (re)built at; a colour edit bumps it
static ImGuiStyle g_base_style;   // the menu's style at 1080 lines
static uint64_t g_last_ns;
static uint64_t g_cost_ns, g_cost_frames;   // CPU time of layout and recording while open, logged per 600 frames

// Sizes are tuned for 1080 lines and follow the window's height. Under 720 lines at 100% display scale they stay at the
// 720 size; that floor grows with the window's DPI, so a small window on a 150% or 200% display (sizes are physical
// pixels) still gets text as large as the display scale asks for.
static float menu_scale(uint32_t h) {
    float least = 720.0f * (float)gfx_window_dpi() / 96.0f;
    return ((float)h >= least ? (float)h : least) / 1080.0f;
}

enum MenuTheme {
    MENU_THEME_DEFAULT = 0,
    MENU_THEME_ZONAI,
    MENU_THEME_SHEIKAH,
    MENU_THEME_BLOOD_MOON,
    MENU_THEME_LIGHT,
    MENU_THEME_RK,       // Ryan Keijzer: the channel logo's colours, its black outline and hair brown with its teal
    MENU_THEME_CUSTOM,   // the player's own palette, TOTK_MENU_COLORS (menu_palette.h)
};

static int menu_theme_current(void) {
    const char *v = cfg_value("TOTK_MENU_THEME");
    if (!v || !*v) return MENU_THEME_DEFAULT;
    if (!strcmp(v, "zonai")) return MENU_THEME_ZONAI;
    if (!strcmp(v, "sheikah")) return MENU_THEME_SHEIKAH;
    if (!strcmp(v, "blood_moon")) return MENU_THEME_BLOOD_MOON;
    if (!strcmp(v, "light")) return MENU_THEME_LIGHT;
    if (!strcmp(v, "rk")) return MENU_THEME_RK;
    if (!strcmp(v, "custom")) return MENU_THEME_CUSTOM;
    return MENU_THEME_DEFAULT;
}

static bool style_is_light(const ImGuiStyle &s) {
    const ImVec4 &bg = s.Colors[ImGuiCol_WindowBg];
    return (bg.x + bg.y + bg.z) > 1.5f;
}

// A palette slot (0xRRGGBB, menu_palette.h) as an ImGui float colour, and back.
static ImVec4 pal_col(uint32_t rgb) {
    return ImVec4(((rgb >> 16) & 0xFF) / 255.0f, ((rgb >> 8) & 0xFF) / 255.0f, (rgb & 0xFF) / 255.0f, 1.0f);
}

static uint32_t pal_rgb(const ImVec4 &c) {
    auto q = [](float x) {
        int v = (int)(x * 255.0f + 0.5f);
        return (uint32_t)(v < 0 ? 0 : v > 255 ? 255 : v);
    };
    return q(c.x) << 16 | q(c.y) << 8 | q(c.z);
}

// Menu colour palettes (TOTK_MENU_THEME). Default is the black pyramid: charcoal stone on royal blue with gold veins.
static void style_init(ImGuiStyle &s, int theme) {
    if (theme == MENU_THEME_LIGHT) ImGui::StyleColorsLight(&s);
    else ImGui::StyleColorsDark(&s);
    s.WindowRounding = 12; s.FrameRounding = 7; s.GrabRounding = 7; s.TabRounding = 7; s.ChildRounding = 9;
    s.WindowPadding = ImVec2(26, 20); s.FramePadding = ImVec2(13, 7); s.ItemSpacing = ImVec2(13, 11);
    s.WindowBorderSize = 0; s.ScrollbarSize = 16;
    ImVec4 *c = s.Colors;
    c[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
    switch (theme) {
    case MENU_THEME_ZONAI: {
        // Deep slate panels with emerald controls and gold highlights.
        ImVec4 gold(0.92f, 0.78f, 0.34f, 1), emerald(0.10f, 0.42f, 0.34f, 1);
        c[ImGuiCol_WindowBg] = ImVec4(0.06f, 0.08f, 0.10f, 0.95f);
        c[ImGuiCol_PopupBg] = ImVec4(0.08f, 0.11f, 0.13f, 0.98f);
        c[ImGuiCol_Text] = ImVec4(0.93f, 0.96f, 0.94f, 1);
        c[ImGuiCol_TextDisabled] = ImVec4(0.58f, 0.68f, 0.66f, 1);
        c[ImGuiCol_FrameBg] = ImVec4(0.11f, 0.16f, 0.18f, 1);
        c[ImGuiCol_FrameBgHovered] = ImVec4(0.13f, 0.28f, 0.26f, 1);
        c[ImGuiCol_FrameBgActive] = ImVec4(0.14f, 0.42f, 0.35f, 1);
        c[ImGuiCol_Button] = ImVec4(0.11f, 0.18f, 0.20f, 1);
        c[ImGuiCol_ButtonHovered] = emerald;
        c[ImGuiCol_ButtonActive] = ImVec4(0.14f, 0.56f, 0.44f, 1);
        c[ImGuiCol_Header] = ImVec4(0.10f, 0.36f, 0.30f, 0.85f);
        c[ImGuiCol_HeaderHovered] = ImVec4(0.12f, 0.46f, 0.37f, 1);
        c[ImGuiCol_HeaderActive] = ImVec4(0.16f, 0.58f, 0.45f, 1);
        c[ImGuiCol_Tab] = ImVec4(0.09f, 0.14f, 0.17f, 1);
        c[ImGuiCol_TabHovered] = emerald;
        c[ImGuiCol_TabSelected] = ImVec4(0.12f, 0.50f, 0.39f, 1);
        c[ImGuiCol_TabSelectedOverline] = gold;
        c[ImGuiCol_NavCursor] = ImVec4(0.94f, 0.80f, 0.36f, 1);
        c[ImGuiCol_Separator] = ImVec4(0.24f, 0.38f, 0.36f, 1);
        c[ImGuiCol_Border] = ImVec4(0.22f, 0.38f, 0.35f, 0.70f);
        c[ImGuiCol_ScrollbarBg] = ImVec4(0.05f, 0.07f, 0.09f, 0.70f);
        c[ImGuiCol_ScrollbarGrab] = ImVec4(0.18f, 0.34f, 0.32f, 1);
        c[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.14f, 0.48f, 0.39f, 1);
        c[ImGuiCol_ScrollbarGrabActive] = gold;
        break;
    }
    case MENU_THEME_SHEIKAH: {
        // Midnight navy panels with luminous cyan controls and amber focus highlight.
        ImVec4 cyan(0.24f, 0.84f, 0.96f, 1), teal(0.10f, 0.34f, 0.48f, 1);
        c[ImGuiCol_WindowBg] = ImVec4(0.04f, 0.07f, 0.13f, 0.95f);
        c[ImGuiCol_PopupBg] = ImVec4(0.06f, 0.10f, 0.17f, 0.98f);
        c[ImGuiCol_Text] = ImVec4(0.92f, 0.96f, 1.00f, 1);
        c[ImGuiCol_TextDisabled] = ImVec4(0.58f, 0.68f, 0.78f, 1);
        c[ImGuiCol_FrameBg] = ImVec4(0.09f, 0.14f, 0.24f, 1);
        c[ImGuiCol_FrameBgHovered] = ImVec4(0.12f, 0.25f, 0.38f, 1);
        c[ImGuiCol_FrameBgActive] = ImVec4(0.12f, 0.40f, 0.56f, 1);
        c[ImGuiCol_Button] = ImVec4(0.09f, 0.15f, 0.26f, 1);
        c[ImGuiCol_ButtonHovered] = teal;
        c[ImGuiCol_ButtonActive] = ImVec4(0.14f, 0.48f, 0.64f, 1);
        c[ImGuiCol_Header] = ImVec4(0.10f, 0.30f, 0.44f, 0.85f);
        c[ImGuiCol_HeaderHovered] = ImVec4(0.12f, 0.42f, 0.58f, 1);
        c[ImGuiCol_HeaderActive] = ImVec4(0.16f, 0.54f, 0.72f, 1);
        c[ImGuiCol_Tab] = ImVec4(0.07f, 0.12f, 0.22f, 1);
        c[ImGuiCol_TabHovered] = teal;
        c[ImGuiCol_TabSelected] = ImVec4(0.12f, 0.42f, 0.58f, 1);
        c[ImGuiCol_TabSelectedOverline] = cyan;
        c[ImGuiCol_NavCursor] = ImVec4(0.98f, 0.68f, 0.22f, 1);
        c[ImGuiCol_Separator] = ImVec4(0.20f, 0.36f, 0.50f, 1);
        c[ImGuiCol_Border] = ImVec4(0.20f, 0.42f, 0.56f, 0.70f);
        c[ImGuiCol_ScrollbarBg] = ImVec4(0.03f, 0.05f, 0.10f, 0.70f);
        c[ImGuiCol_ScrollbarGrab] = ImVec4(0.16f, 0.30f, 0.46f, 1);
        c[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.20f, 0.52f, 0.68f, 1);
        c[ImGuiCol_ScrollbarGrabActive] = cyan;
        break;
    }
    case MENU_THEME_BLOOD_MOON: {
        // Obsidian panels with crimson accents and warm ivory text.
        ImVec4 scarlet(0.94f, 0.34f, 0.30f, 1), crimson(0.42f, 0.13f, 0.15f, 1);
        c[ImGuiCol_WindowBg] = ImVec4(0.07f, 0.04f, 0.05f, 0.95f);
        c[ImGuiCol_PopupBg] = ImVec4(0.10f, 0.06f, 0.07f, 0.98f);
        c[ImGuiCol_Text] = ImVec4(0.97f, 0.93f, 0.87f, 1);
        c[ImGuiCol_TextDisabled] = ImVec4(0.68f, 0.58f, 0.56f, 1);
        c[ImGuiCol_FrameBg] = ImVec4(0.16f, 0.09f, 0.10f, 1);
        c[ImGuiCol_FrameBgHovered] = ImVec4(0.34f, 0.12f, 0.14f, 1);
        c[ImGuiCol_FrameBgActive] = ImVec4(0.52f, 0.15f, 0.18f, 1);
        c[ImGuiCol_Button] = ImVec4(0.18f, 0.09f, 0.10f, 1);
        c[ImGuiCol_ButtonHovered] = crimson;
        c[ImGuiCol_ButtonActive] = ImVec4(0.58f, 0.17f, 0.19f, 1);
        c[ImGuiCol_Header] = ImVec4(0.38f, 0.12f, 0.14f, 0.85f);
        c[ImGuiCol_HeaderHovered] = ImVec4(0.50f, 0.16f, 0.18f, 1);
        c[ImGuiCol_HeaderActive] = ImVec4(0.64f, 0.20f, 0.22f, 1);
        c[ImGuiCol_Tab] = ImVec4(0.14f, 0.07f, 0.08f, 1);
        c[ImGuiCol_TabHovered] = crimson;
        c[ImGuiCol_TabSelected] = ImVec4(0.54f, 0.15f, 0.18f, 1);
        c[ImGuiCol_TabSelectedOverline] = scarlet;
        c[ImGuiCol_NavCursor] = ImVec4(0.96f, 0.42f, 0.34f, 1);
        c[ImGuiCol_Separator] = ImVec4(0.38f, 0.20f, 0.22f, 1);
        c[ImGuiCol_Border] = ImVec4(0.45f, 0.18f, 0.20f, 0.70f);
        c[ImGuiCol_ScrollbarBg] = ImVec4(0.05f, 0.03f, 0.04f, 0.70f);
        c[ImGuiCol_ScrollbarGrab] = ImVec4(0.32f, 0.14f, 0.16f, 1);
        c[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.52f, 0.18f, 0.20f, 1);
        c[ImGuiCol_ScrollbarGrabActive] = scarlet;
        break;
    }
    case MENU_THEME_RK: {
        // Ryan Keijzer: only the channel logo's colours (the pixel-art avatar) and lighter or darker shades of them. A
        // dark theme on the logo's black outline: hair-brown panels, the letters' shadow teal for what is selected,
        // the smile's white for text, the skin for muted text and the logo teal #3AD4B8 as the accent (cursor, title,
        // selected-tab line, group headings, cost notes, checks and grabs). The rows' values, notes and the Restart /
        // Quit buttons follow it too (option_rows.cpp query_row_theme and row_warn_col, quit_confirm's danger colours).
        ImVec4 teal = pal_col(0x3AD4B8), shadow = pal_col(0x2C8B7A), hair = pal_col(0x55311C);
        ImVec4 hair_lit = pal_col(0x6E4429), hair_dark = pal_col(0x2F1B0F), bg = pal_col(0x0C0D0B);
        c[ImGuiCol_WindowBg] = ImVec4(bg.x, bg.y, bg.z, 0.95f);
        c[ImGuiCol_PopupBg] = ImVec4(0.10f, 0.10f, 0.09f, 0.98f);   // the outline lightened, #1A1B18
        c[ImGuiCol_Text] = pal_col(0xFFFFFF);
        c[ImGuiCol_TextDisabled] = pal_col(0xCD8962);
        c[ImGuiCol_FrameBg] = hair;
        c[ImGuiCol_FrameBgHovered] = hair_lit;
        c[ImGuiCol_FrameBgActive] = shadow;
        c[ImGuiCol_Button] = hair;
        c[ImGuiCol_ButtonHovered] = hair_lit;
        c[ImGuiCol_ButtonActive] = shadow;
        c[ImGuiCol_Header] = ImVec4(shadow.x, shadow.y, shadow.z, 0.85f);
        c[ImGuiCol_HeaderHovered] = pal_col(0x47C5B4);
        c[ImGuiCol_HeaderActive] = teal;
        c[ImGuiCol_Tab] = hair_dark;
        c[ImGuiCol_TabHovered] = hair;
        c[ImGuiCol_TabSelected] = shadow;
        c[ImGuiCol_TabSelectedOverline] = teal;
        c[ImGuiCol_NavCursor] = teal;
        c[ImGuiCol_Separator] = hair;
        c[ImGuiCol_Border] = ImVec4(hair.x, hair.y, hair.z, 0.70f);
        c[ImGuiCol_ScrollbarBg] = ImVec4(bg.x, bg.y, bg.z, 0.70f);
        c[ImGuiCol_ScrollbarGrab] = hair;
        c[ImGuiCol_ScrollbarGrabHovered] = hair_lit;
        c[ImGuiCol_ScrollbarGrabActive] = teal;
        c[ImGuiCol_CheckMark] = teal;
        c[ImGuiCol_SliderGrab] = teal;
        c[ImGuiCol_SliderGrabActive] = pal_col(0x75E1CD);   // the logo teal lightened
        c[ImGuiCol_TextSelectedBg] = ImVec4(shadow.x, shadow.y, shadow.z, 0.60f);
        break;
    }
    case MENU_THEME_LIGHT: {
        // Warm parchment panels with dark ink text and deep bronze-amber highlights.
        ImVec4 bronze(0.58f, 0.34f, 0.08f, 1), ochre_hov(0.80f, 0.74f, 0.61f, 1);
        c[ImGuiCol_WindowBg] = ImVec4(0.95f, 0.92f, 0.85f, 0.97f);
        c[ImGuiCol_PopupBg] = ImVec4(0.97f, 0.94f, 0.88f, 0.98f);
        c[ImGuiCol_Text] = ImVec4(0.12f, 0.11f, 0.09f, 1);
        c[ImGuiCol_TextDisabled] = ImVec4(0.40f, 0.36f, 0.30f, 1);
        c[ImGuiCol_FrameBg] = ImVec4(0.88f, 0.84f, 0.75f, 1);
        c[ImGuiCol_FrameBgHovered] = ImVec4(0.82f, 0.77f, 0.66f, 1);
        c[ImGuiCol_FrameBgActive] = ImVec4(0.76f, 0.69f, 0.56f, 1);
        c[ImGuiCol_Button] = ImVec4(0.86f, 0.82f, 0.72f, 1);
        c[ImGuiCol_ButtonHovered] = ochre_hov;
        c[ImGuiCol_ButtonActive] = ImVec4(0.71f, 0.64f, 0.50f, 1);
        c[ImGuiCol_Header] = ImVec4(0.82f, 0.76f, 0.63f, 0.85f);
        c[ImGuiCol_HeaderHovered] = ImVec4(0.76f, 0.69f, 0.55f, 1);
        c[ImGuiCol_HeaderActive] = ImVec4(0.69f, 0.60f, 0.45f, 1);
        c[ImGuiCol_Tab] = ImVec4(0.88f, 0.84f, 0.75f, 1);
        c[ImGuiCol_TabHovered] = ochre_hov;
        c[ImGuiCol_TabSelected] = ImVec4(0.74f, 0.66f, 0.50f, 1);
        c[ImGuiCol_TabSelectedOverline] = bronze;
        c[ImGuiCol_NavCursor] = ImVec4(0.64f, 0.36f, 0.06f, 1);
        c[ImGuiCol_Separator] = ImVec4(0.68f, 0.62f, 0.52f, 1);
        c[ImGuiCol_Border] = ImVec4(0.66f, 0.60f, 0.49f, 0.85f);
        c[ImGuiCol_ScrollbarBg] = ImVec4(0.90f, 0.86f, 0.78f, 0.80f);
        c[ImGuiCol_ScrollbarGrab] = ImVec4(0.72f, 0.66f, 0.55f, 1);
        c[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.62f, 0.55f, 0.44f, 1);
        c[ImGuiCol_ScrollbarGrabActive] = bronze;
        break;
    }
    case MENU_THEME_CUSTOM: {
        // The player's own palette (TOTK_MENU_COLORS, menu_palette.h): ten slots onto the style's controls.
        // A missing or malformed string leaves the dark base style.
        uint32_t pal[MENU_PALETTE_SLOTS];
        const char *v = cfg_value("TOTK_MENU_COLORS");
        if (!v || menu_palette_parse(v, pal) != MENU_PALETTE_SLOTS) break;
        ImVec4 bg = pal_col(pal[0]), panel = pal_col(pal[1]), hov = pal_col(pal[2]), act = pal_col(pal[3]);
        ImVec4 head = pal_col(pal[4]), text = pal_col(pal[5]), muted = pal_col(pal[6]);
        ImVec4 acc = pal_col(pal[7]), sep = pal_col(pal[8]);
        c[ImGuiCol_WindowBg] = ImVec4(bg.x, bg.y, bg.z, 0.95f);
        c[ImGuiCol_PopupBg] = ImVec4(bg.x, bg.y, bg.z, 0.98f);
        c[ImGuiCol_ScrollbarBg] = ImVec4(bg.x * 0.8f, bg.y * 0.8f, bg.z * 0.8f, 0.70f);
        c[ImGuiCol_FrameBg] = panel;
        c[ImGuiCol_FrameBgHovered] = hov;
        c[ImGuiCol_FrameBgActive] = act;
        c[ImGuiCol_Button] = panel;
        c[ImGuiCol_ButtonHovered] = hov;
        c[ImGuiCol_ButtonActive] = act;
        c[ImGuiCol_Header] = ImVec4(head.x, head.y, head.z, 0.85f);
        c[ImGuiCol_HeaderHovered] = head;
        c[ImGuiCol_HeaderActive] = head;
        c[ImGuiCol_Tab] = panel;
        c[ImGuiCol_TabHovered] = hov;
        c[ImGuiCol_TabSelected] = act;
        c[ImGuiCol_TabSelectedOverline] = acc;
        c[ImGuiCol_NavCursor] = acc;
        c[ImGuiCol_Separator] = sep;
        c[ImGuiCol_Border] = ImVec4(sep.x, sep.y, sep.z, 0.70f);
        c[ImGuiCol_ScrollbarGrab] = panel;
        c[ImGuiCol_ScrollbarGrabHovered] = hov;
        c[ImGuiCol_ScrollbarGrabActive] = acc;
        c[ImGuiCol_Text] = text;
        c[ImGuiCol_TextDisabled] = muted;
        break;
    }
    case MENU_THEME_DEFAULT:
    default: {
        // Our default, the black pyramid: charcoal stone panels on a deep navy ground, royal-blue controls and
        // cursor, and the gold of the stone's veins on the title and the selected tab's line.
        ImVec4 blue = pal_col(0x497BD2), royal = pal_col(0x2C55A5), stone = pal_col(0x302F31);
        ImVec4 stone_hi = pal_col(0x3C3C3E), gold = pal_col(0xD4B678), navy = pal_col(0x293368), bg = pal_col(0x1A2048);
        c[ImGuiCol_WindowBg] = ImVec4(bg.x, bg.y, bg.z, 0.95f);
        c[ImGuiCol_PopupBg] = ImVec4(0.12f, 0.14f, 0.30f, 0.98f);
        c[ImGuiCol_Text] = pal_col(0xEEF0F4);
        c[ImGuiCol_TextDisabled] = pal_col(0x9A9899);
        c[ImGuiCol_FrameBg] = stone;
        c[ImGuiCol_FrameBgHovered] = stone_hi;
        c[ImGuiCol_FrameBgActive] = royal;
        c[ImGuiCol_Button] = stone;
        c[ImGuiCol_ButtonHovered] = stone_hi;
        c[ImGuiCol_ButtonActive] = royal;
        c[ImGuiCol_Header] = ImVec4(navy.x, navy.y, navy.z, 0.85f);
        c[ImGuiCol_HeaderHovered] = pal_col(0x34428A);
        c[ImGuiCol_HeaderActive] = royal;
        c[ImGuiCol_Tab] = pal_col(0x262528);
        c[ImGuiCol_TabHovered] = stone_hi;
        c[ImGuiCol_TabSelected] = royal;
        c[ImGuiCol_TabSelectedOverline] = gold;
        c[ImGuiCol_NavCursor] = blue;
        c[ImGuiCol_Separator] = pal_col(0x3B393A);
        c[ImGuiCol_Border] = ImVec4(0.35f, 0.33f, 0.33f, 0.70f);
        c[ImGuiCol_ScrollbarBg] = ImVec4(0.07f, 0.09f, 0.20f, 0.70f);
        c[ImGuiCol_ScrollbarGrab] = stone_hi;
        c[ImGuiCol_ScrollbarGrabHovered] = pal_col(0x585453);
        c[ImGuiCol_ScrollbarGrabActive] = blue;
        break;
    }
    }
}

// The palette the menu draws from right now: with the custom theme, TOTK_MENU_COLORS when it holds all ten slots;
// otherwise the applied theme's own colours, read back off the unscaled base style. A custom palette left in totk.ini
// after switching back to a built-in theme is not shown, so an edit starts from the theme on screen. The General tab's
// colour rows show it; editing one writes it back with the theme on custom (menu_colors_apply).
static void menu_palette_effective(uint32_t pal[MENU_PALETTE_SLOTS]) {
    const char *v = cfg_value("TOTK_MENU_COLORS");
    if (menu_theme_current() == MENU_THEME_CUSTOM && v && menu_palette_parse(v, pal) == MENU_PALETTE_SLOTS) return;
    const ImGuiStyle &s = g_base_style;
    pal[0] = pal_rgb(s.Colors[ImGuiCol_WindowBg]);
    pal[1] = pal_rgb(s.Colors[ImGuiCol_Button]);
    pal[2] = pal_rgb(s.Colors[ImGuiCol_ButtonHovered]);
    pal[3] = pal_rgb(s.Colors[ImGuiCol_ButtonActive]);
    pal[4] = pal_rgb(s.Colors[ImGuiCol_Header]);
    pal[5] = pal_rgb(s.Colors[ImGuiCol_Text]);
    pal[6] = pal_rgb(s.Colors[ImGuiCol_TextDisabled]);
    pal[7] = pal_rgb(s.Colors[ImGuiCol_NavCursor]);
    pal[8] = pal_rgb(s.Colors[ImGuiCol_Separator]);
    pal[9] = menu_theme_current() == MENU_THEME_RK ? 0xE4BEA9u   // the rows' warning colours (option_rows.cpp)
             : style_is_light(s)                     ? 0xB33B17u
                                                     : 0xF2A361u;
}

// Writes a palette as the custom one: the ten colours to TOTK_MENU_COLORS, the theme to custom, and
// the save scheduled. The style follows on the next frame (g_style_cfg_ver).
static void menu_colors_apply(const uint32_t pal[MENU_PALETTE_SLOTS]) {
    char buf[96];
    if (!menu_palette_format(buf, sizeof buf, pal)) return;
    cfg_set("TOTK_MENU_COLORS", buf);
    cfg_set("TOTK_MENU_THEME", "custom");
    opt_save_soon();
}

static void dock_fit(void);   // ui/menu_dock.inc: the tabs this game offers

static void make_context(void) {
    dock_fit();
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    io.BackendPlatformName = "totk_menu";
    g_style_theme = menu_theme_current();
    style_init(g_base_style, g_style_theme);
    ImGui::GetStyle() = g_base_style;
    g_style_cfg_ver = cfg_set_version();
    g_ctx_ok = 1;
}

static void vk_down(void) {
    if (!g_vk_ok) return;
    menu_bg_release();   // its descriptor set comes from the back end's pool
    ImGui_ImplVulkan_Shutdown();
    g_vk_ok = 0;
    g_font_scale = 0;
}

static int vk_up(const MenuTarget *t) {
    if (g_vk_ok && g_vk_fmt == t->format) return 1;
    if (g_vk_ok) {   // the swapchain changed format: pipelines for the new one
        vk_queue_lock();
        vkQueueWaitIdle(t->queue);
        vk_queue_unlock();
        vk_down();
    }
    ImGui_ImplVulkan_InitInfo ii = {};
    ii.ApiVersion = VK_API_VERSION_1_3;
    ii.Instance = t->instance;
    ii.PhysicalDevice = t->phys;
    ii.Device = t->device;
    ii.QueueFamily = t->queue_family;
    ii.Queue = t->queue;
    ii.DescriptorPoolSize = 16;
    ii.MinImageCount = 2;
    ii.ImageCount = 4;   // vertex buffers rotate per recorded frame: more than gfx_present.c's 2 frames in flight
    ii.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
    ii.UseDynamicRendering = true;
    g_vk_fmt = t->format;
    ii.PipelineRenderingCreateInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    ii.PipelineRenderingCreateInfo.colorAttachmentCount = 1;
    ii.PipelineRenderingCreateInfo.pColorAttachmentFormats = &g_vk_fmt;
    if (!ImGui_ImplVulkan_Init(&ii)) return 0;
    g_vk_ok = 1;
    return 1;
}

// Roboto Medium (Latin with Latin Extended-A for the French oe and the Vietnamese letters Latin-1 lacks:
// 0x0100-0x01B0, the combining marks 0x0300-0x0323 and 0x1EA0-0x1EF9; Cyrillic, dashes and quotes) at 26 px per
// 1080 lines, with the glyphs of the Japanese, Korean and Chinese language names merged in from a system font when
// there is one (each language is named in its own script). A catalog row also holds menu text (Japanese, Korean,
// Simplified Chinese), so every string of the row goes into the builder: the merged font must cover the whole menu
// of that language, not only its name. Made again when the window height changes; the old texture goes after the
// queue is idle (CreateFontsTexture).
static const ImWchar kRanges[] = {0x0020, 0x01B0, 0x0300, 0x0323, 0x0400, 0x052F, 0x1EA0, 0x1EF9, 0x2010, 0x2027, 0x2039, 0x203A, 0};   // 2039/203A: the ‹ › of link rows and search results
static const struct { const char *lang; UiTextId name; } kCjk[] = {
    {"ja", UI_MENU_LANGNAME_JA}, {"ko", UI_MENU_LANGNAME_KO}, {"zh-Hans", UI_MENU_LANGNAME_ZH_HANS},
    {"zh-Hant", UI_MENU_LANGNAME_ZH_HANT},
};

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

// 1 when Dear ImGui can take this font file: more than the 100 bytes AddFontFromMemoryTTF asserts on, every table of its
// directory inside the file (stb_truetype reads tables without bounds checks, so a cut-off file faults when the glyphs
// are made), and stb_truetype parses it. ImGui asserts on a font it cannot parse, and an assert ends the process with
// 0xc0000409 and no line in the log.
static int font_usable(const uint8_t *d, uint64_t n) {
    if (!d || n <= 100 || n > INT_MAX) return 0;
    int off = stbtt_GetFontOffsetForIndex(d, 0);
    if (off < 0 || (uint64_t)off + 12 > n) return 0;
    uint32_t tables = (uint32_t)d[off + 4] << 8 | d[off + 5];
    if ((uint64_t)off + 12 + 16ull * tables > n) return 0;
    for (uint32_t i = 0; i < tables; i++) {
        const uint8_t *r = d + off + 12 + 16 * i;
        if ((uint64_t)be32(r + 8) + be32(r + 12) > n) return 0;
    }
    stbtt_fontinfo fi;
    g_font_bad = 0;
    return stbtt_InitFont(&fi, d, off) && !g_font_bad;
}

extern "C" int menu_font_check(void) {
    uint64_t n = sizeof roboto_ttf;
    uint8_t *bad = (uint8_t *)malloc(n);
    if (!bad) return 0;
    memcpy(bad, roboto_ttf, n);
    uint32_t tables = (uint32_t)bad[4] << 8 | bad[5];
    for (uint32_t i = 0; i < tables; i++)
        if (!memcmp(bad + 12 + 16 * i, "cmap", 4)) memset(bad + 12 + 16 * i, 0, 4);   // no character map
    int ok = font_usable(roboto_ttf, n) && !font_usable(roboto_ttf, 4096) && !font_usable(roboto_ttf, 100) &&
             !font_usable(bad, n);
    memset(bad, 0, 4);             // an unknown font tag
    ok = ok && !font_usable(bad, n);
    free(bad);
    return ok;
}

// The glyphs of every string of a catalog row (ui_text_visit), for the font that draws that language.
static void add_row_glyphs(void *ctx, const char *text) {
    static_cast<ImFontGlyphRangesBuilder *>(ctx)->AddText(text);
}

static int fonts_up(float scale) {
    enum { N = sizeof kCjk / sizeof *kCjk };
    ImFontAtlas *fa = ImGui::GetIO().Fonts;
    fa->Clear();
    // A whole pixel size. stb_truetype lays a glyph out at the size it is handed, and 26 * (1440 / 1080) = 34.67 puts
    // every horizontal stem on a 0.67 pixel edge, which draws as a thin, washed-out line: on a 1440-line window with a
    // 125% display (the usual 2K desktop) the whole menu reads light and fuzzy. Rounded, the stems keep their weight
    // and every row gets the same line height. Oversampling stays on automatic (2 across under 36 px, 1 above), as it
    // was.
    const float px = floorf(26.0f * scale + 0.5f);
    ImFontConfig fc;
    fc.FontDataOwnedByAtlas = false;
    // The player's font (TOTK_MENU_FONT, a .ttf or .otf in the fonts folder) draws the menu when the font parser
    // reads it; the built-in Roboto otherwise. The CJK system fonts merge over it below, as over Roboto. The buffer
    // stays alive until the atlas texture is built, like the system font data.
    const char *font_file = cfg_value("TOTK_MENU_FONT");
    if (!font_file) font_file = "";
    uint8_t *user_data = NULL;
    uint64_t user_size = 0;
    const void *base = roboto_ttf;
    int base_size = (int)sizeof roboto_ttf;
    const char *base_name = "built-in Roboto";
    if (*font_file) {
        char path[512];
        snprintf(path, sizeof path, "fonts/%s", font_file);
        user_data = plat_file_read(path, &user_size);
        if (!user_data || !font_usable(user_data, user_size)) {
            rt_log("menu: menu font %s left out: the font parser cannot read it (%llu bytes); using the built-in font",
                   path, (unsigned long long)(user_data ? user_size : 0));
            free(user_data);
            user_data = NULL;
        } else {
            base = user_data;
            base_size = (int)user_size;
            base_name = font_file;
        }
    }
    fa->AddFontFromMemoryTTF((void *)base, base_size, px, &fc, kRanges);
    uint8_t *data[N] = {};
    ImVector<ImWchar> ranges[N];
    // The menu's own language first: Dear ImGui keeps the glyph that reached the atlas first ("Don't overwrite existing
    // glyphs", imgui_draw.cpp). Japanese merged first drew every code point the Japanese and the Simplified Chinese
    // fonts share (直, 者, 每, 骨 ...) in its Japanese shape in a Simplified Chinese menu.
    const char *lang = menu_text_lang();
    int order[N];
    int n = 0;
    for (int i = 0; i < N; i++)
        if (!strcmp(kCjk[i].lang, lang)) order[n++] = i;
    for (int i = 0; i < N; i++)
        if (strcmp(kCjk[i].lang, lang)) order[n++] = i;
    int merged = 0;
    for (int pos = 0; pos < N; pos++) {
        const int i = order[pos];
        char path[512];
        uint64_t size = 0;
        if (!plat_font_path(kCjk[i].lang, path, sizeof path) || !(data[i] = plat_file_read(path, &size))) continue;
        if (!font_usable(data[i], size)) {
            rt_log("menu: system font %s left out: the font parser cannot read it (%llu bytes)", path,
                   (unsigned long long)size);
            free(data[i]);
            data[i] = NULL;
            continue;
        }
        merged++;
        ImFontGlyphRangesBuilder b;
        b.AddText(ui_text_in("en", kCjk[i].name));
        ui_text_visit(kCjk[i].lang, add_row_glyphs, &b);
        // Text the menu shows that no catalog row holds: a mod's cheat names and its folder name,
        // both read from disk at runtime. Their glyphs would otherwise fall back to the missing-glyph box.
        for (int k = 0; k < cheats_count(); k++)
            if (const CheatInfo *ci = cheats_info(k); ci && ci->name) b.AddText(ci->name);
        for (int k = 0; k < mods_count(); k++)
            if (const ModInfo *mi = mods_at(k); mi) b.AddText(mi->name);
        // Add amiibo filenames so they display correctly in the menu
        amiibo_collect_filenames(add_row_glyphs, &b);
        
        b.BuildRanges(&ranges[i]);
        ImFontConfig mc;
        mc.MergeMode = true;
        mc.FontDataOwnedByAtlas = false;
        fa->AddFontFromMemoryTTF(data[i], (int)size, px, &mc, ranges[i].Data);
    }
    vk_queue_lock();   // the upload submits on the queue and waits for it
    int ok = ImGui_ImplVulkan_CreateFontsTexture();
    vk_queue_unlock();
    const int tex_w = fa->TexWidth, tex_h = fa->TexHeight;
    fa->ClearInputData();   // the glyphs are in the texture: the font files and the pixels are not needed again
    fa->ClearTexData();
    for (uint8_t *d : data) free(d);
    free(user_data);
    rt_log("menu: font atlas at %.1f px (26 x %.3f), texture %dx%d, base font %s, menu language %s first, language "
           "names from %d of %d system fonts",
           px, scale, tex_w, tex_h, base_name, lang, merged, (int)N);
    g_font_scale = ok ? scale : 0;
    snprintf(g_font_lang, sizeof g_font_lang, "%s", lang);   // a catalog code, "zh-Hans" the longest
    // The file the atlas was built for, the one TOTK_MENU_FONT asked for even when the parser refused it: the
    // reapply hook rebuilds only when the setting itself changes, not every frame after a bad file.
    snprintf(g_font_file, sizeof g_font_file, "%s", font_file);
    return ok;
}

extern "C" void menu_vk_release(void) {
    if (g_ctx_ok) vk_down();
}

// ---- test hooks
// TOTK_MENU_TEST=<frame>[:<frames per page>]: at that presented frame the menu opens on its first tab; each tab stays
// <frames per page> frames (default 30) and its last frame's swapchain image goes to TOTK_MENU_TEST_DIR (default: the
// working directory) as menu-test-<frame>-<page>.png; after the last tab the menu closes.
// TOTK_MENU_TEST_QUERY=<words>[|<words>...]: after the last page, one more shot per query, of the search results.
// TOTK_MENU_TEST_FOCUS=<row id> (such as ##update_notes or TOTK_AUTO_UPDATE): on each tab that has that row, the cursor
// goes to it, so the page scrolls to it and the description pane shows its text.
// TOTK_MENU_TEST_SET=<frame>:<key>=<value>[,<key>=<value>...][;<frame>:...]: cfg_set of each key (TOTK_ prefix
// optional) at that presented frame; changes live settings with no input, menu open or not. totk.ini is written only by
// the pseudo-key SAVE=1 (cfg_save, as a row change does; a failed write shows the menu's save note). PICK_<key>=<value>
// sets a choice row's key as a pick from its list does, so the row's change handler runs on its next draw (a level row
// that writes other settings); the menu has to be open on the row's page then.
// The row functions (draw_page): each draws a set of related rows. Where a row stands in the menu is the plan's to say
// (ui/menu_dock.inc kDock), not the function's.
enum { TAB_DISPLAY, TAB_PERFORMANCE, TAB_IMAGE, TAB_LIGHTING, TAB_MATERIALS, TAB_COLOR, TAB_LOOKS, TAB_SHADERS,
       TAB_GAMEPLAY, TAB_ONLINE, TAB_PLAYERS, TAB_TRADE, TAB_CONNECTION, TAB_QOL, TAB_INVENTORY, TAB_CONTROLS, TAB_KEYBINDS, TAB_CAMERA,
       TAB_MODS, TAB_TEXPACKS, TAB_AUTOBUILD, TAB_AMIIBO, TAB_ACTORS, TAB_OUTFITS, TAB_CHEATS,
       TAB_GENERAL, TAB_COMPANION, TAB_SOUND, TAB_ADVANCED, TAB_COUNT };
enum { TEST_PAGE_FRAMES = 30, TEST_SETS = 64 };
struct TestSet { uint64_t frame; char key[64], value[64]; };
static struct {
    int parsed;
    uint64_t at;          // TOTK_MENU_TEST frame; 0 none
    uint64_t per_page;
    uint64_t opened;      // the frame the hook opened the menu; 0 not yet
    int page;             // the tab being shot; -1 none
    TestSet sets[TEST_SETS];
    int n_sets, next_set; // TOTK_MENU_TEST_SET, in frame order
} g_test = {0, 0, 0, 0, -1, {}, 0, 0};

static void test_parse(void) {
    g_test.parsed = 1;
    if (const char *e = cfg_get("TOTK_MENU_TEST")) {
        long long at = atoll(e), per = 0;
        if (const char *c = strchr(e, ':')) per = atoll(c + 1);
        g_test.at = at > 0 ? (uint64_t)at : 0;
        g_test.per_page = per > 0 ? (uint64_t)per : TEST_PAGE_FRAMES;
    }
    const char *s = cfg_get("TOTK_MENU_TEST_SET");
    while (s && *s) {   // groups "<frame>:<key>=<value>,..." separated by ';'
        char *end;
        unsigned long long f = strtoull(s, &end, 10);
        if (*end != ':') break;
        s = end + 1;
        while (*s && *s != ';' && g_test.n_sets < TEST_SETS) {
            size_t n = strcspn(s, ",;");
            const char *eq = (const char *)memchr(s, '=', n);
            if (eq) {
                TestSet &t = g_test.sets[g_test.n_sets++];
                t.frame = f;
                int kn = (int)(eq - s), vn = (int)(s + n - eq - 1);
                snprintf(t.key, sizeof t.key, "%s%.*s", strncmp(s, "TOTK_", 5) ? "TOTK_" : "", kn, s);
                snprintf(t.value, sizeof t.value, "%.*s", vn, eq + 1);
            }
            s += n;
            if (*s == ',') s++;
        }
        while (*s && *s != ';') s++;
        if (*s == ';') s++;
    }
    if (g_test.at || g_test.n_sets)
        rt_log("menu: test hook: open at frame %llu, %llu frames per page, %d settings changes",
               (unsigned long long)g_test.at, (unsigned long long)g_test.per_page, g_test.n_sets);
}

// MENU_KEY=<key name> in TOTK_MENU_TEST_SET: a key or button of the menu (ImGui::GetKeyName, "DownArrow", "GamepadFaceLeft")
// tapped, or held with a + before the name until the same name comes with a -. MENU_PAGE=<number>: that page of the menu.
struct TestKey { ImGuiKey key; int down, up; };   // up: released again in the next frame
static std::vector<TestKey> g_test_keys;
static int g_test_page = -1;

static void test_key(const char *v) {
    const char mode = *v == '+' || *v == '-' ? *v++ : 0;
    for (int k = ImGuiKey_NamedKey_BEGIN; k < ImGuiKey_NamedKey_END; k++)
        if (!strcmp(ImGui::GetKeyName((ImGuiKey)k), v)) g_test_keys.push_back({(ImGuiKey)k, mode != '-', !mode});
}

static void test_keys_frame(ImGuiIO &io) {
    std::vector<TestKey> later;
    for (const TestKey &k : g_test_keys) {
        io.AddKeyEvent(k.key, k.down != 0);
        if (k.key >= ImGuiKey_GamepadStart && k.key <= ImGuiKey_GamepadRStickDown) io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
        if (k.up) later.push_back({k.key, 0, 0});
    }
    g_test_keys = later;
}

static int g_prof_shot_req;
static char g_prof_shot_path[512];

static void test_apply_sets(uint64_t frame) {
    for (; g_test.next_set < g_test.n_sets && g_test.sets[g_test.next_set].frame <= frame; g_test.next_set++) {
        const TestSet &t = g_test.sets[g_test.next_set];
        rt_log("menu: test hook: frame %llu: %s=%s", (unsigned long long)frame, t.key, t.value);
        if (!strcmp(t.key, "TOTK_SAVE")) rt_log("menu: test hook: cfg_save %s", cfg_save() ? "wrote" : "failed");
        else if (!strncmp(t.key, "TOTK_PICK_", 10)) {
            char key[64];
            snprintf(key, sizeof key, "TOTK_%s", t.key + 10);
            opt_test_pick(key, t.value);
        }
        else if (!strcmp(t.key, "TOTK_FX_BYPASS_TEST")) fx_bypass_toggle();   // the effects bypass key without a keyboard
        else if (!strcmp(t.key, "TOTK_ARMOR_TEST")) {
            // the armor sets' menu rows without the menu: save:N, wear:N, clear:N, name:N:<text>,
            // auto:N:<never, depths, cold, hot or night> (N 1..9; a value cannot hold a comma or a semicolon), next, back
            int n = 0, used = 0;
            char what[16] = "";
            sscanf(t.value, "%15[a-z]%n", what, &used);
            const char *rest = t.value + used;
            if (*rest == ':') n = atoi(rest + 1) - 1, rest = strchr(rest + 1, ':');
            if (!strcmp(what, "save")) armor_sets_save(n);
            else if (!strcmp(what, "wear")) armor_sets_wear(n);
            else if (!strcmp(what, "clear")) armor_sets_clear(n);
            else if (!strcmp(what, "name")) armor_sets_name(n, rest ? rest + 1 : "");
            else if (!strcmp(what, "auto")) {
                static const char *const words[ARMOR_AUTO_COUNT] = {"never", "depths", "cold", "hot", "night"};
                int when = ARMOR_AUTO_NEVER;
                for (int w = 0; rest && w < ARMOR_AUTO_COUNT; w++)
                    if (!strcmp(rest + 1, words[w])) when = w;
                armor_sets_auto(n, when);
            }
            else if (!strcmp(what, "next") || !strcmp(what, "back")) armor_sets_hotkey(what[0] == 'b');
        }
        else if (!strcmp(t.key, "TOTK_DYE_TEST")) {
            // the dye rows without the menu: all, head, body or legs:N (0..15); skin, hair, eyes or nails:N, with :own
            // for this outfit only; shared; ask (reads the outfit, which the others need first)
            static const char *const what[] = {"head", "body", "legs", "all", "skin", "hair", "eyes", "nails"};
            const char *colon = strchr(t.value, ':');
            ArmorDyeState s;
            const int ok = armor_dye_state(&s);
            for (int i = 0; colon && i < 8; i++)
                if (!strncmp(t.value, what[i], colon - t.value) && !what[i][colon - t.value]) {
                    if (i < 4) armor_dye_wear(i, atoi(colon + 1));
                    else armor_dye_look(i - 4, atoi(colon + 1), strstr(colon, ":own") != nullptr);
                }
            if (!strcmp(t.value, "shared")) armor_dye_shared();
            if (ok)
                rt_log("armor dye: test: %s %d, %s %d, %s %d; ZGW %d: skin %d%s hair %d%s eyes %d%s nails %d%s", s.actor[0],
                       s.dye[0], s.actor[1], s.dye[1], s.actor[2], s.dye[2], s.zgw, s.look[0], s.own[0] ? " own" : "",
                       s.look[1], s.own[1] ? " own" : "", s.look[2], s.own[2] ? " own" : "", s.look[3], s.own[3] ? " own" : "");
            else rt_log("armor dye: test: nothing read yet");
        }
        else if (!strcmp(t.key, "TOTK_OUTFIT_TEST")) outfits_test(t.value);   // the Outfits page without the menu (ui/outfits_page.cpp)
        else if (!strcmp(t.key, "TOTK_SCREENSHOT_TEST")) screenshot_request();   // a press of the screenshot button
        else if (!strcmp(t.key, "TOTK_CAM_VIEW_TEST")) {   // the saved views' two menu buttons: save:N, go:N (N 1..5)
            const char *n = strchr(t.value, ':');
            int slot = n ? atoi(n + 1) - 1 : -1;
            rt_log("menu: test hook: view %s %s", t.value,
                   (strncmp(t.value, "save", 4) ? freecam_view_go(slot) : freecam_view_save(slot)) ? "done" : "refused");
        }
        else if (!strcmp(t.key, "TOTK_LAYOUT_TEST")) {
            // the layout editor (and the menu: pos, down, up) without a hand on the mouse: open, pos:<x>:<y> (fractions of the window), down, up,
            // save:<name>, name:<text in the name field>, close
            float x = 0, y = 0;
            if (!strcmp(t.value, "open")) set_open(1), layout_edit_start();
            else if (!strcmp(t.value, "close")) set_open(0);
            else if (!strncmp(t.value, "save:", 5)) layout_edit_save(t.value + 5);
            else if (!strncmp(t.value, "name:", 5)) layout_edit_type(t.value + 5);
            else if (sscanf(t.value, "pos:%f:%f", &x, &y) == 2) {
                x *= ImGui::GetIO().DisplaySize.x, y *= ImGui::GetIO().DisplaySize.y;
                if (g_test.page >= 0) ImGui::GetIO().AddMousePosEvent(x, y);   // the page hook drops the window's own events
                else menu_event_mouse_pos(x, y);
            } else if (g_test.page >= 0) ImGui::GetIO().AddMouseButtonEvent(0, !strcmp(t.value, "down"));
            else menu_event_mouse_button(0, !strcmp(t.value, "down"));
        }
        else if (!strcmp(t.key, "TOTK_MENU_KEY")) test_key(t.value);
        else if (!strcmp(t.key, "TOTK_MENU_PAGE")) g_test_page = atoi(t.value);
        else if (!strcmp(t.key, "TOTK_PROF_PIN")) menu_prof_pin_baseline();
        else if (!strcmp(t.key, "TOTK_PROF_CSV")) menu_prof_export_csv();
        else if (!strcmp(t.key, "TOTK_PROF_SHOT")) {
            const char *dir = cfg_get("TOTK_MENU_TEST_DIR");
            snprintf(g_prof_shot_path, sizeof g_prof_shot_path, "%s/%s", dir ? dir : ".", t.value);
            g_prof_shot_req = 1;
        }
        else cfg_set(t.key, t.value);
    }
}

// ---- the lists the Screen and Game tabs build
enum { MAX_GPUS = 8 };
static char g_gpu_names[MAX_GPUS][VK_MAX_PHYSICAL_DEVICE_NAME_SIZE];
static int g_gpu_n = -1;   // -1: not listed yet

// The Vulkan devices in vkEnumeratePhysicalDevices order, which TOTK_GPU_INDEX counts in (vk_device.c pick_device).
static void list_gpus(VkInstance inst) {
    if (g_gpu_n >= 0) return;
    VkPhysicalDevice pd[MAX_GPUS];
    uint32_t n = MAX_GPUS;
    if (vkEnumeratePhysicalDevices(inst, &n, pd) < 0) n = 0;   // VK_INCOMPLETE keeps the first MAX_GPUS
    for (uint32_t i = 0; i < n; i++) {
        VkPhysicalDeviceProperties p;
        vkGetPhysicalDeviceProperties(pd[i], &p);
        snprintf(g_gpu_names[i], sizeof g_gpu_names[i], "%s", p.deviceName);
    }
    g_gpu_n = (int)n;
}

// A size typed as <width>x<height> (opt_typed_row) for key: set when both fit lo..hi, rounded down to even numbers
// (the game resolution keeps them even, resolution.c decide); otherwise a toast says nothing changed.
static void set_typed_size(const char *key, const char *typed, int lo_w, int lo_h, int hi_w, int hi_h) {
    int w = 0, h = 0;
    char tail;
    if (sscanf(typed, "%dx%d%c", &w, &h, &tail) != 2 || w < lo_w || h < lo_h || w > hi_w || h > hi_h) {
        menu_toast(UI_MENU_ENTRY_BAD, 3000);
        return;
    }
    char v[24];
    snprintf(v, sizeof v, "%dx%d", w & ~1, h & ~1);
    cfg_set(key, v);
    opt_save_soon();
}

// Window sizes: the common 16:9 sizes that fit the monitor, the 1920x1080 default and the current size.
static const int kSizes[][2] = {{1280, 720}, {1366, 768}, {1600, 900}, {1920, 1080}, {2560, 1440}, {3200, 1800},
                                {3840, 2160}};
enum { MAX_SIZES = sizeof kSizes / sizeof *kSizes + 1 };

static void row_window_size(void) {
    // The window size is not used while the game fills the screen, so say that rather than leaving a row that looks live
    // and does nothing when it is stepped.
    if (gfx_cfg_fullscreen())
        opt_disable_next(UI_MENU_WINDOW_SIZE_FULLSCREEN);
    int sz[MAX_SIZES][2], n = 0, mw = 0, mh = 0, cw = 0, ch = 0;
    int have = gfx_window_monitor_size(&mw, &mh);
    int cur_ok = sscanf(cfg_value("TOTK_WINDOW_SIZE"), "%dx%d", &cw, &ch) == 2;
    bool listed = false;
    for (size_t i = 0; i < sizeof kSizes / sizeof *kSizes; i++) {
        int w = kSizes[i][0], h = kSizes[i][1];
        bool cur = cur_ok && w == cw && h == ch;
        if (have && (w > mw || h > mh) && !cur && !(w == 1920 && h == 1080)) continue;
        listed |= cur;
        sz[n][0] = w, sz[n][1] = h, n++;
    }
    if (cur_ok && !listed) {   // the current size where its area puts it
        int at = n;
        while (at > 0 && (long)sz[at - 1][0] * sz[at - 1][1] > (long)cw * ch) at--;
        memmove(sz[at + 1], sz[at], sizeof sz[0] * (n - at));
        sz[at][0] = cw, sz[at][1] = ch, n++;
    }
    char vals[MAX_SIZES][24], shown[MAX_SIZES][32];
    const char *pv[MAX_SIZES], *pn[MAX_SIZES];
    for (int i = 0; i < n; i++) {
        snprintf(vals[i], sizeof vals[i], "%dx%d", sz[i][0], sz[i][1]);
        snprintf(shown[i], sizeof shown[i], "%d × %d", sz[i][0], sz[i][1]);   // U+00D7, the multiplication sign
        pv[i] = vals[i];
        pn[i] = shown[i];
    }
    opt_choice_list("TOTK_WINDOW_SIZE", UI_MENU_WINDOW_SIZE, pv, pn, n, UI_MENU_WINDOW_SIZE_DESC);
    // any other size typed in; gfx_present.c takes 640x360 to 7680x4320
    if (gfx_cfg_fullscreen()) opt_disable_next(UI_MENU_WINDOW_SIZE_FULLSCREEN);
    char typed[24];
    if (opt_typed_row("##window_size_typed", UI_MENU_WINDOW_SIZE_TYPED, UI_MENU_WINDOW_SIZE_TYPED_DESC,
                      cfg_value("TOTK_WINDOW_SIZE"), "x", typed, sizeof typed))
        set_typed_size("TOTK_WINDOW_SIZE", typed, 640, 360, 7680, 4320);
}

// ---- the folders the next start needs (romfs.c romfs_folders_missing): a game resolution of another shape needs its
// layout's folder, and Xbox, PlayStation or PC prompts their folder, at that shape too. The setup writes them for the
// displays it saw and the prompts totk.ini had then (installer/steps.py Prepare, PcPrompts, Shapes). When the
// resolution, the HUD width, the prompts or the pad layout ask for one it lacks, the generator starts for the next
// start (romfs_folders_prepare: child processes, the menu does not wait), once per request: a request stays the same
// for SETTLE_NS first, so stepping through the sizes starts none for the ones passed. The notes under the resolution
// and the prompts say so (row_output_res, prompts_note); when it could not start they say that and offer a retry. The
// file checks run when the request changes; a worker watches a request being made once a second.
enum { SETTLE_NS = 1500000000 };
// One persistent worker sleeps when idle. It never holds its lock across file checks; menu frames only try the
// cached result once a second. A new request cancels the old result even if its file check was already in flight.
static struct {
    PlatMutex lock;
    PlatCond wake;
    bool started, active;
    unsigned serial, result_serial, w, h;
    const char *want;
    int missing;
} g_folder_check = {PLAT_MUTEX_INIT, PLAT_COND_INIT, false, false, 0, 0, 0, 0, nullptr, 0};

static void folders_check_worker(void *) {
    plat_mutex_lock(&g_folder_check.lock);
    for (;;) {
        while (!g_folder_check.active) plat_cond_wait(&g_folder_check.wake, &g_folder_check.lock);
        unsigned serial = g_folder_check.serial, w = g_folder_check.w, h = g_folder_check.h;
        const char *want = g_folder_check.want;
        plat_mutex_unlock(&g_folder_check.lock);
        int missing = romfs_folders_missing(w, h, want);
        plat_mutex_lock(&g_folder_check.lock);
        if (serial != g_folder_check.serial) continue;
        g_folder_check.missing = missing;
        g_folder_check.result_serial = serial;
        if (!missing) g_folder_check.active = false;
        uint64_t next = plat_now_ns() + 1000000000ull;
        while (g_folder_check.active && serial == g_folder_check.serial) {
            uint64_t at = plat_now_ns();
            if (at >= next) break;
            plat_cond_wait_ns(&g_folder_check.wake, &g_folder_check.lock, next - at);
        }
    }
}

static void folders_check_cancel(void) {
    plat_mutex_lock(&g_folder_check.lock);
    g_folder_check.serial++;
    g_folder_check.active = false;
    plat_cond_signal(&g_folder_check.wake);
    plat_mutex_unlock(&g_folder_check.lock);
}

static bool folders_check_begin(unsigned w, unsigned h, const char *want) {
    plat_mutex_lock(&g_folder_check.lock);
    if (!g_folder_check.started) {
        if (!plat_thread_spawn(folders_check_worker, nullptr, "folder-check", 0)) {
            plat_mutex_unlock(&g_folder_check.lock);
            rt_log("menu: could not start the folder completion worker");
            return false;
        }
        g_folder_check.started = true;
    }
    g_folder_check.serial++;
    g_folder_check.w = w, g_folder_check.h = h, g_folder_check.want = want;
    g_folder_check.active = true;
    plat_cond_signal(&g_folder_check.wake);
    plat_mutex_unlock(&g_folder_check.lock);
    return true;
}

static struct {
    unsigned seen;            // cfg_version of the last look at the settings
    char request[160];        // output_res|hud_width|prompts folder in the settings
    unsigned w, h;
    const char *want;         // input_prompts_folder of the settings (a string literal), NULL for the game's own
    int missing;              // ROMFS_NEED_* for request
    uint64_t at;              // plat_now_ns from which request starts; 0 none waiting
    char asked[160];          // the request started last
    int started;              // for asked: 1 running, -1 failed to start
    uint64_t check_at;        // next completion check while the menu is open
} g_folders = {~0u, "", 0, 0, nullptr, 0, 0, "", 0, 0};

static void folders_start(void) {
    g_folders.at = 0;
    snprintf(g_folders.asked, sizeof g_folders.asked, "%s", g_folders.request);
    g_folders.started = romfs_folders_prepare(g_folders.w, g_folders.h, g_folders.want) ? 1 : -1;
    if (g_folders.started > 0 && !folders_check_begin(g_folders.w, g_folders.h, g_folders.want))
        g_folders.started = -1;
    g_folders.check_at = plat_now_ns() + 1000000000ull;
}

// On every frame the menu lays out (now: start a waiting request at once, as the menu closes). 1 while a request
// waits.
static int folders_tick(bool now) {
    unsigned v = cfg_set_version();
    if (v != g_folders.seen) {
        g_folders.seen = v;
        const char *layout = cfg_value("TOTK_PAD_LAYOUT");
        const char *want = input_prompts_folder(input_prompts_pick(cfg_get("TOTK_PROMPTS"), layout), layout);
        // Without an output_res the display's shape: the default falls back to 1920x1080 while that shape lacks the
        // prompts' folder, and the folders made for it bring the shape back at the next start (cfg_screen_size).
        unsigned s[2] = {0, 0};
        if (!cfg_screen_size(s) && sscanf(cfg_value("TOTK_OUTPUT_RES"), "%ux%u", &s[0], &s[1]) != 2) s[0] = s[1] = 0;
        char request[sizeof g_folders.request];
        snprintf(request, sizeof request, "%ux%u|%s|%s", s[0], s[1], cfg_value("TOTK_HUD_WIDTH"), want ? want : "");
        if (strcmp(request, g_folders.request)) {
            folders_check_cancel();
            snprintf(g_folders.request, sizeof g_folders.request, "%s", request);
            unsigned w = s[0], h = s[1];
            g_folders.w = w, g_folders.h = h, g_folders.want = want;
            g_folders.missing = w && h ? romfs_folders_missing(w, h, want) : 0;
            g_folders.at = g_folders.missing && strcmp(request, g_folders.asked) && romfs_folders_can_prepare()
                               ? plat_now_ns() + SETTLE_NS : 0;
            // Returning to the last launched request resumes its watcher without starting its generator twice.
            if (g_folders.missing && !strcmp(request, g_folders.asked) && g_folders.started > 0 &&
                !folders_check_begin(w, h, want))
                g_folders.started = -1;
        }
    }
    // Closed-menu frames do no completion work. The worker keeps watching, so reopening can take its cached result.
    if (!now && g_folders.missing && g_folders.started > 0 &&
        !strcmp(g_folders.asked, g_folders.request) && plat_now_ns() >= g_folders.check_at) {
        if (plat_mutex_trylock(&g_folder_check.lock)) {
            if (g_folder_check.result_serial == g_folder_check.serial) g_folders.missing = g_folder_check.missing;
            plat_mutex_unlock(&g_folder_check.lock);
            g_folders.check_at = plat_now_ns() + 1000000000ull;
        }
    }
    if (!g_folders.at || (!now && plat_now_ns() < g_folders.at)) return g_folders.at != 0;
    folders_start();
    return 0;
}

// What happens to the folders of the request in the settings that need (a mask of ROMFS_NEED_*): 0 none missing or
// no tools to make them, 1 being made (or about to start), -1 the generator did not start.
static int folders_state(int need) {
    if (!(g_folders.missing & need)) return 0;
    if (g_folders.at) return 1;
    return g_folders.started && !strcmp(g_folders.asked, g_folders.request) ? g_folders.started : 0;
}

// The retry under a row whose folders did not start.
static void folders_retry(const char *id, int need) {
    if (folders_state(need) < 0 && opt_button(id, UI_MENU_PREPARE_RETRY, UI_MENU_PREPARE_RETRY_DESC)) folders_start();
}

// The game resolution (resolution.c): 16:9 sizes from its smallest, 1280x720 (for weak GPUs), up, the common 21:9 and
// 32:9 monitor sizes (7680x2160: the 57-inch dual-4K ones), the 16:10 screens of the Steam Deck, handhelds and laptops, the 3:2 screens of laptops and
// tablets (Surface, Framework), the 4:3 screens of CRT monitors and iPads and the 19.5:9 and 20:9 screens of phones a
// game is streamed to (the camera and the HUD follow another shape, resolution.c res_init; the installer lays the HUD
// out for each, installer/screens.py ASPECT_SIZES), and the current value when it is another size: any shape from 4:3
// to 32:9 gets a layout of its own (cfg.c cfg_shape_size).
static void row_output_res(void) {
    static const char *const vals[] = {"1280x720", "1600x900", "1920x1080", "2560x1440", "3200x1800", "3840x2160",
                                       "2560x1080", "3440x1440", "3840x1600", "5120x2160", "3840x1080", "5120x1440", "7680x2160",
                                       "1280x800", "1680x1050", "1920x1200", "2560x1600",
                                       "1920x1280", "2160x1440", "2256x1504", "2880x1920", "3000x2000",
                                       "1440x1080", "1600x1200", "2048x1536", "2732x2048",
                                       "2340x1080", "3120x1440", "2400x1080", "3200x1440"};
    enum { N = sizeof vals / sizeof *vals };
    char shown[N][32];
    const char *names[N];
    for (int i = 0; i < N; i++) {
        int w = 0, h = 0;
        sscanf(vals[i], "%dx%d", &w, &h);
        snprintf(shown[i], sizeof shown[i], "%d × %d", w, h);   // U+00D7, the multiplication sign
        names[i] = shown[i];
    }
    // A size of another shape needs that shape's folders (romfs.c overlay_init): the layout, and with Xbox,
    // PlayStation or PC prompts the prompts' one too. Without them the game draws 16:9 with bars or keeps the Switch
    // prompts; folders_tick starts their generator, and the row says they are being made, or that the setup's tools
    // are missing or did not start.
    const int need = ROMFS_NEED_LAYOUT | ROMFS_NEED_SHAPED_PROMPTS;
    int state = folders_state(need);
    const char *note = !(g_folders.missing & need) ? nullptr
                       : state > 0                 ? menu_text(UI_MENU_OUTPUT_RES_PREPARING)
                       : state < 0                 ? menu_text(UI_MENU_SHAPE_PREPARE_FAILED)
                                                   : menu_text(UI_MENU_OUTPUT_RES_NO_LAYOUT);
    opt_choice_list("TOTK_OUTPUT_RES", UI_MENU_OUTPUT_RES, vals, names, N, UI_MENU_OUTPUT_RES_DESC, -1, note);
    folders_retry("##shape_prepare", need);
    // any other size typed in, in the range resolution.c decide takes
    char typed[24];
    if (opt_typed_row("##output_res_typed", UI_MENU_OUTPUT_RES_TYPED, UI_MENU_OUTPUT_RES_TYPED_DESC,
                      cfg_value("TOTK_OUTPUT_RES"), "x", typed, sizeof typed))
        set_typed_size("TOTK_OUTPUT_RES", typed, 1280, 720, 7680, 4320);
}

// Offer only caps narrower than the canonical layout, using the same tolerance as romfs.c hud_suffix and Shapes.
// This also keeps a selected 21:9 cap visible after changing to a slightly wider-than-21:9 game resolution.
static void row_hud_width(void) {
    unsigned w = 0, h = 0, shape[2];
    if (sscanf(cfg_value("TOTK_OUTPUT_RES"), "%ux%u", &w, &h) != 2 || !h) return;
    shape[0] = w, shape[1] = h;
    cfg_shape_size(w, h, shape);
    double aspect = (double)shape[0] / shape[1];
    if (16.0 / 9 >= aspect * 0.99) return;
    const char *vals[3] = {"full", "21:9", "16:9"}, *names[3] = {menu_text(UI_MENU_HUD_WIDTH_FULL), "21:9", "16:9"};
    int n = 21.0 / 9 < aspect * 0.99 ? 3 : 2;
    if (n == 2) vals[1] = vals[2], names[1] = names[2];
    opt_choice_list("TOTK_HUD_WIDTH", UI_MENU_HUD_WIDTH, vals, names, n, UI_MENU_HUD_WIDTH_DESC);
}

// The 3D scene upscaler (vk_dlaa.c): off, NVIDIA DLSS, AMD FSR 3.1 or AMD FSR 4. An engine that cannot run here is
// left out of the steps, and the note under the value says why; a totk.ini that names it anyway shows it, with the
// same note. FSR 4 is Windows only (AMD ships no Linux libraries): elsewhere it is left out without a note.
// Returns the value the settings name ("off", "dlss", "fsr3", "fsr4"; without scene_upscaler, dlaa = 1 is "dlss").
static const char *row_scene_upscaler(void) {
    enum { N = 5 };
    static const char *const all[N] = {"off", "dlss", "fsr3", "fsr4", "taa"};
    static const int engines[N] = {UPSCALER_OFF, UPSCALER_DLSS, UPSCALER_FSR3, UPSCALER_FSR4, UPSCALER_TAA};
    static const UiTextId ids[N] = {UI_MENU_SCENE_UPSCALER_OFF, UI_MENU_SCENE_UPSCALER_DLSS, UI_MENU_SCENE_UPSCALER_FSR3,
                                    UI_MENU_SCENE_UPSCALER_FSR4, UI_MENU_SCENE_UPSCALER_TAA};
    const char *now = cfg_scene_upscaler();
    const char *vals[N], *names[N];
    static char note[256];
    note[0] = 0;
    int n = 0, cur = -1;
    for (int i = 0; i < N; i++) {
        int why = vk_upscaler_missing(engines[i]);
        if (why && (why != UPSCALER_MISSING_OS || !strcmp(now, all[i]))) {
            UiTextId t = engines[i] == UPSCALER_FSR4
                             ? (why == UPSCALER_MISSING_DLL  ? UI_MENU_SCENE_UPSCALER_NO_FSR4_DLL
                                : why == UPSCALER_MISSING_OS ? UI_MENU_SCENE_UPSCALER_NO_FSR4_OS
                                                             : UI_MENU_SCENE_UPSCALER_NO_FSR4_GPU)
                         : why == UPSCALER_MISSING_DLL ? UI_MENU_SCENE_UPSCALER_NO_DLSS_DLL
                                                       : UI_MENU_SCENE_UPSCALER_NO_DLSS_GPU;
            size_t k = strlen(note);
            snprintf(note + k, sizeof note - k, "%s%s", k ? "; " : "", menu_text(t));
        }
        if (why && strcmp(now, all[i])) continue;
        if (!strcmp(now, all[i])) cur = n;
        vals[n] = all[i], names[n] = menu_text(ids[i]), n++;
    }
    opt_choice_list("TOTK_SCENE_UPSCALER", UI_MENU_SCENE_UPSCALER, vals, names, n, UI_MENU_SCENE_UPSCALER_DESC, cur,
                    note[0] ? note : nullptr);
    return cfg_scene_upscaler();
}

static void row_render_scale(void) {
    static const char *const vals[] = {"game", "50", "67", "75", "100", "125", "150", "200"};
    enum { N = sizeof vals / sizeof *vals };
    char shown[N][32];
    const char *names[N];
    names[0] = menu_text(UI_MENU_RENDER_SCALE_GAME);
    for (int i = 1; i < N; i++) {
        snprintf(shown[i], sizeof shown[i], "%s %%", vals[i]);
        names[i] = shown[i];
    }
    opt_choice_list("TOTK_RENDER_SCALE", UI_MENU_RENDER_SCALE, vals, names, N, UI_MENU_RENDER_SCALE_DESC);
    // any percentage resolution.c decide takes (25..400), typed or stepped; "game" shows and steps from the game's
    // own 83 % (5/6), so a step from it moves to 82 or 84 % rather than to the bottom of the range
    const char *rs = cfg_value("TOTK_RENDER_SCALE");
    opt_number_entry("##render_scale_exact", "TOTK_RENDER_SCALE", UI_MENU_RENDER_SCALE_EXACT,
                     UI_MENU_RENDER_SCALE_EXACT_DESC, 25, 400, strcmp(rs, "game") ? atoi(rs) : 83, "%d %%");
}

static void row_shadow_res(void) {
    static const char *const vals[] = {"game", "256", "512", "768", "1024", "1536", "2048"};
    enum { N = sizeof vals / sizeof *vals };
    const char *names[N];
    names[0] = menu_text(UI_MENU_SHADOW_RES_GAME);
    for (int i = 1; i < N; i++) names[i] = vals[i];
    opt_choice_list("TOTK_SHADOW_RES", UI_MENU_SHADOW_RES, vals, names, N, UI_MENU_SHADOW_RES_DESC);
}

static void row_shadow_scale(void) {
    static const char *const vals[] = {"1", "2", "3", "4"};
    static const char *const names[] = {"960 (1x)", "1920 (2x)", "2880 (3x)", "3840 (4x)"};
    opt_choice_list("TOTK_SHADOW_SCALE", UI_MENU_SHADOW_SCALE, vals, names, 4, UI_MENU_SHADOW_SCALE_DESC);
}

static void row_shadow_range(void) {
    static const char *const vals[] = {"100", "150", "200", "300"};
    static const char *const names[] = {"160 m (1x)", "240 m (1.5x)", "320 m (2x)", "480 m (3x)"};
    opt_choice_list("TOTK_SHADOW_RANGE", UI_MENU_SHADOW_RANGE, vals, names, 4, UI_MENU_SHADOW_RANGE_DESC);
}

static void row_grass_range(void) {
    static const char *const vals[] = {"50", "100", "150", "200", "300", "400"};
    static const char *const names[] = {"31 m (0.5x)", "62 m (1x)",  "94 m (1.5x)",
                                        "125 m (2x)",  "188 m (3x)", "250 m (4x)"};
    opt_choice_list("TOTK_GRASS_RANGE", UI_MENU_GRASS_RANGE, vals, names, 6, UI_MENU_GRASS_RANGE_DESC);
}

// TOTK_DRAW_DISTANCE (draw_distance.c): the static actors' draw radii and the LOD middle band, with the actor heaps
// grown to hold the extra actors (resolution.c res_heapdef_build)
static void row_draw_distance(void) {
    static const char *const vals[] = {"off", "subtle", "balanced", "extended"};
    const char *names[4] = {menu_text(UI_MENU_OFF), menu_text(UI_MENU_DRAW_DISTANCE_SUBTLE),
                            menu_text(UI_MENU_DRAW_DISTANCE_BALANCED), menu_text(UI_MENU_DRAW_DISTANCE_EXTENDED)};
    opt_choice_list("TOTK_DRAW_DISTANCE", UI_MENU_DRAW_DISTANCE, vals, names, 4, UI_MENU_DRAW_DISTANCE_DESC);
}

static void row_gpu(void) {
    const char *vals[MAX_GPUS + 1], *names[MAX_GPUS + 1];
    char idx[MAX_GPUS][4];
    vals[0] = "";
    names[0] = menu_text(UI_MENU_GPU_AUTO);
    for (int i = 0; i < g_gpu_n; i++) {
        snprintf(idx[i], sizeof idx[i], "%d", i);
        vals[i + 1] = idx[i];
        names[i + 1] = g_gpu_names[i];
    }
    opt_choice_list("TOTK_GPU_INDEX", UI_MENU_GPU, vals, names, g_gpu_n + 1, UI_MENU_GPU_DESC);
}

// The game language: one entry per Mals language file the running game build ships (ui_text_game_langs), each under
// its own name. A code that names no entry exactly (older "en", "fr-CA" on a build without it) selects the first entry
// of the same catalog language.
static void row_game_lang(void) {
    UiGameLang langs[16];
    // On 1.2.1, expose Portuguese (Brazil) in the selector when the user imported 1.4.3's USpt archive.
    int lang_ver = (rt_game_version < 143 && ov_pt_br_pack_path(NULL, 0)) ? 143 : rt_game_version;
    int n = ui_text_game_langs(lang_ver, langs, 16);
    const char *vals[17], *names[17];
    vals[0] = "";
    names[0] = menu_text(UI_MENU_GAME_LANG_AUTO);
    const char *now = cfg_value("TOTK_LANG");
    int cur = *now ? -1 : 0;
    for (int i = 1; i <= n; i++) {
        vals[i] = langs[i - 1].code;
        names[i] = menu_text(langs[i - 1].name);
        if (*now && !strcmp(now, vals[i])) cur = i;
    }
    for (int i = 1; i <= n && *now && cur < 0; i++)
        if (!strcmp(ui_text_lang(now), ui_text_lang(vals[i]))) cur = i;
    opt_choice_list("TOTK_LANG", UI_MENU_GAME_LANG, vals, names, n + 1, UI_MENU_GAME_LANG_DESC, cur);
}

// Game 1.2.1 only: import (or remove) 1.4.3 Brazilian Portuguese text from the player's own 1.4.3 files
// (ptbr_import.c, tools/import_ptbr.py). Game 1.4.3 already ships Mals/USpt natively, so nothing is drawn there.
static void row_pt_br_import(void) {
    if (rt_game_version >= 143) return;
    char state[512], line[1024] = "", value[64] = "";
    uint64_t secs = 0;
    PtBrImportState st = ptbr_import_state(state, sizeof state, &secs);
    int installed = ov_pt_br_pack_path(NULL, 0);
    switch (st) {
    case PTBR_PICKING: snprintf(line, sizeof line, "%s", menu_text(UI_MENU_PTBR_PICKING)); break;
    case PTBR_PICKING_KEYS: snprintf(line, sizeof line, "%s", menu_text(UI_MENU_PTBR_PICKING_KEYS)); break;
    case PTBR_IMPORTING:
        snprintf(line, sizeof line, menu_text(UI_MENU_PTBR_IMPORTING), state, (unsigned long long)secs);
        break;
    case PTBR_DONE: snprintf(line, sizeof line, menu_text(UI_MENU_PTBR_DONE), state); break;
    case PTBR_FAILED: snprintf(line, sizeof line, menu_text(UI_MENU_PTBR_FAILED), state); break;
    default: break;
    }
    if (st == PTBR_PICKING || st == PTBR_PICKING_KEYS) snprintf(value, sizeof value, "...");
    else if (st == PTBR_IMPORTING) snprintf(value, sizeof value, "%llu s", (unsigned long long)secs);
    else if (installed) snprintf(value, sizeof value, "%s", menu_text(UI_MENU_PTBR_INSTALLED));

    if (!ptbr_import_supported()) opt_disable_next(UI_MENU_UPDATE_NO_KIT);
    if (opt_button("##ptbr_import", UI_MENU_PTBR_IMPORT, UI_MENU_PTBR_IMPORT_DESC, value))
        ptbr_import_start(menu_text(UI_MENU_PTBR_TYPE), menu_text(UI_MENU_PTBR_KEYS_TYPE));
    if (line[0]) opt_text_str(line, st == PTBR_FAILED);
    if (installed && st != PTBR_PICKING && st != PTBR_PICKING_KEYS && st != PTBR_IMPORTING) {
        if (opt_button("##ptbr_remove", UI_MENU_PTBR_REMOVE, UI_MENU_PTBR_REMOVE_DESC))
            ptbr_import_remove();
    }
}

// The frame limit (frame_rate.c limit_parse): a selector of the usual rates and the monitor's rate (stored as
// "display"), and under it the exact rate typed in, 30 to 240. A typed rate that is not in the list shows in the
// selector as "Custom (75 FPS)". Unset, the older fps60 = 0 still means 30.
static void row_fps_limit() {
    // 72 divides 144 Hz evenly and 80 divides 240 Hz
    static const char *const rates[] = {"30", "40", "45", "60", "72", "80", "90", "120", "144"};
    static const UiTextId rate_names[] = {UI_MENU_FPS_30, UI_MENU_FPS_40, UI_MENU_FPS_45, UI_MENU_FPS_60, UI_MENU_FPS_72,
                                          UI_MENU_FPS_80, UI_MENU_FPS_90, UI_MENU_FPS_120, UI_MENU_FPS_144};
    enum { RATES = sizeof rates / sizeof *rates };
    static char top[64], custom[48], custom_val[8];
    double hz = gfx_window_refresh_hz();
    if (hz > 0) snprintf(top, sizeof top, menu_text(UI_MENU_FPS_DISPLAY_HZ), hz);
    else snprintf(top, sizeof top, "%s", menu_text(UI_MENU_FPS_DISPLAY));
    // the limit in effect as frame_rate.c reads it: 0 for display, above 240 is 240, anything else not 30..240 is 60
    const char *set = cfg_get("TOTK_FPS_LIMIT"), *old = cfg_get("TOTK_FPS60");
    int now;
    if (set && !strcasecmp(set, "display")) now = 0;
    else if ((!set || !*set) && old && !strcmp(old, "0")) now = 30;
    else {
        now = (int)lround(cfg_double("TOTK_FPS_LIMIT"));
        if (now > 240) now = 240;
        if (now < 30) now = 60;
    }
    const char *vals[RATES + 2], *names[RATES + 2];
    int n = 0, cur = -1;
    for (int i = 0; i < RATES; i++, n++) {
        vals[n] = rates[i], names[n] = menu_text(rate_names[i]);
        if (now == atoi(rates[i])) cur = n;
    }
    vals[n] = "display", names[n] = top;
    if (!now) cur = n;
    n++;
    if (cur < 0) {   // a typed rate: its own entry, so the selector names what is in effect
        snprintf(custom_val, sizeof custom_val, "%d", now);
        snprintf(custom, sizeof custom, menu_text(UI_MENU_FPS_CUSTOM), now);
        vals[n] = custom_val, names[n] = custom, cur = n++;
    }
    opt_choice_list("TOTK_FPS_LIMIT", UI_MENU_FPS_LIMIT, vals, names, n, UI_MENU_FPS_LIMIT_DESC, cur);
    // the monitor's rate shows as its number, so typing or stepping starts from it
    int exact = now ? now : hz > 0 ? (int)fmin(lround(hz), 240) : -1;
    opt_number_entry("##fps_limit_exact", "TOTK_FPS_LIMIT", UI_MENU_FPS_EXACT, UI_MENU_FPS_EXACT_DESC, 30, 240, exact,
                     "%d FPS");
}

// The menu's name of a TOTK_VK_PRESENT mode (gfx_window_present_mode); NULL for another.
static const char *present_name(const char *mode) {
    static const struct { const char *mode; UiTextId name; } names[] = {
        {"mailbox", UI_MENU_PRESENT_MAILBOX}, {"fifo", UI_MENU_PRESENT_VSYNC}, {"immediate", UI_MENU_PRESENT_IMMEDIATE},
        {"adaptive", UI_MENU_PRESENT_ADAPTIVE},
    };
    for (const auto &n : names)
        if (!strcmp(n.mode, mode)) return menu_text(n.name);
    return nullptr;
}

// "in use: VSync" under the Presentation value when the swapchain got another mode than the setting (a driver without
// mailbox gets fifo); NULL when they agree or before the first swapchain.
static const char *present_note(void) {
    const char *got = gfx_window_present_mode(), *name = present_name(got);
    if (!*got || !strcmp(got, cfg_value("TOTK_VK_PRESENT")) || !name) return nullptr;
    static char note[96];
    snprintf(note, sizeof note, menu_text(UI_MENU_PRESENT_IN_USE), name);
    return note;
}

// ---- the tabs
// Colour adjustment (vk_color.c): a profile writes the four values (STS78721's presets, issue #136); moving one of them
// makes the profile Custom.
// Legacy rows_color() retired in favour of tab_color() (Milestone 1 Plan C).
static void __attribute__((unused)) rows_color(void) {
    static const struct { const char *name, *b, *c, *s, *g; } presets[] = {
        {"default", "0", "100", "100", "1"}, {"vivid", "0", "115", "135", "0.95"}, {"clarity", "2", "110", "115", "1"}};
    static const UiTextId names[] = {UI_MENU_COLOR_DEFAULT, UI_MENU_COLOR_VIVID, UI_MENU_COLOR_CLARITY,
                                     UI_MENU_COLOR_CUSTOM};
    opt_group(UI_MENU_COLOR);
    if (opt_choice("TOTK_COLOR_PRESET", UI_MENU_COLOR_PRESET, names, 4, UI_MENU_COLOR_PRESET_DESC)) {
        const char *p = cfg_stored("TOTK_COLOR_PRESET");
        for (const auto &e : presets)
            if (!strcmp(p, e.name)) {
                cfg_set("TOTK_COLOR_BRIGHTNESS", e.b), cfg_set("TOTK_COLOR_CONTRAST", e.c);
                cfg_set("TOTK_COLOR_SATURATION", e.s), cfg_set("TOTK_COLOR_GAMMA", e.g);
                cfg_save();
            }
    }
    bool moved = opt_slider("TOTK_COLOR_BRIGHTNESS", UI_MENU_COLOR_BRIGHTNESS, -30, 30, UI_MENU_COLOR_BRIGHTNESS_DESC, 1,
                            "%+.0f %%");
    moved |= opt_slider("TOTK_COLOR_CONTRAST", UI_MENU_COLOR_CONTRAST, 70, 150, UI_MENU_COLOR_CONTRAST_DESC, 5, "%.0f %%");
    moved |= opt_slider("TOTK_COLOR_SATURATION", UI_MENU_COLOR_SATURATION, 50, 200, UI_MENU_COLOR_SATURATION_DESC, 5,
                        "%.0f %%");
    moved |= opt_slider("TOTK_COLOR_GAMMA", UI_MENU_COLOR_GAMMA, 0.8f, 1.2f, UI_MENU_COLOR_GAMMA_DESC, 0.02f, "%.2f");
    if (moved && strcmp(cfg_stored("TOTK_COLOR_PRESET"), "custom")) {
        cfg_set("TOTK_COLOR_PRESET", "custom");
        cfg_save();
    }
}

static void go_to(int tab, const char *key);

// A page's confirmation opens at the level of the menu's window, where it is drawn (BeginPopupModal looks it up there).
// The rows are drawn inside the list, a level below, so the window opens what they asked for afterwards (layout_dock).
static const char *g_ask_popup;
static char g_asked_from[64];   // the row that had the cursor when it opened: Cancel goes back there
static void ask_popup(const char *id) {
    g_ask_popup = id;
}
static void hotkey_summary(const char *pad_setting, const char *key_setting, char *out, size_t cap);

// Recommended for this PC (cfg.c cfg_recommended_preset): the row names the profile, its description lists the
// values it would change before anything is applied, and applying it says whether totk.ini took them.
static void row_device_preset(void) {
    int mw = 0, mh = 0;
    gfx_window_monitor_size(&mw, &mh);
    const char *gpu = g_gpu_n > 0 ? g_gpu_names[0] : "";
    const char *gi = cfg_get("TOTK_GPU_INDEX");
    if (gi && *gi) {
        int idx = atoi(gi);
        if (idx >= 0 && idx < g_gpu_n) gpu = g_gpu_names[idx];
    }
    char preset_lbl[96], changes[1024], desc[1536];
    cfg_recommended_preset(gpu, mw, mh, preset_lbl, sizeof preset_lbl, 0);
    cfg_recommended_preview(gpu, mw, mh, changes, sizeof changes);
    snprintf(desc, sizeof desc, "%s\n\n%s\n%s", menu_text(UI_MENU_DEVICE_PRESET_DESC),
             menu_text(changes[0] ? UI_MENU_DEVICE_PRESET_PREVIEW : UI_MENU_DEVICE_PRESET_SAME), changes);
    if (opt_text_row("##device_preset", menu_text(UI_MENU_DEVICE_PRESET), preset_lbl, nullptr, desc, false) == 2) {
        bool ok = cfg_recommended_preset(gpu, mw, mh, preset_lbl, sizeof preset_lbl, 1) != 0;
        menu_toast(ok ? UI_MENU_DEVICE_PRESET_APPLIED : UI_MENU_SAVE_FAILED, 3500);
    }
}

// "in use: Borderless fullscreen" under Window mode while the display refuses exclusive fullscreen; NULL otherwise.
static const char *window_mode_note(void) {
    if (gfx_cfg_fullscreen() != 2 || gfx_window_fullscreen_mode() != 1) return nullptr;
    static char note[96];
    snprintf(note, sizeof note, menu_text(UI_MENU_PRESENT_IN_USE), menu_text(UI_MENU_WM_BORDERLESS));
    return note;
}

// Display: the window, the output picture and how the game image is fitted to it. What renders the 3D scene is on
// Image quality, the frame rate on Performance; both are linked here because players look for them here first.
static void tab_display(float scale) {
    opt_begin("##screen", scale);
    row_device_preset();

    opt_group(UI_MENU_GRP_WINDOW);
    static const UiTextId window_mode[] = {UI_MENU_WM_WINDOWED, UI_MENU_WM_BORDERLESS, UI_MENU_WM_EXCLUSIVE};
    opt_choice("TOTK_FULLSCREEN", UI_MENU_WINDOW_MODE, window_mode, 3, UI_MENU_WINDOW_MODE_DESC, window_mode_note());
    row_window_size();
    // in cfg.c's value order (mailbox|fifo|immediate|adaptive): opt_choice pairs names and values by position
    static const UiTextId present[] = {UI_MENU_PRESENT_MAILBOX, UI_MENU_PRESENT_VSYNC, UI_MENU_PRESENT_IMMEDIATE,
                                       UI_MENU_PRESENT_ADAPTIVE};
    opt_choice("TOTK_VK_PRESENT", UI_MENU_PRESENT, present, 4, UI_MENU_PRESENT_DESC, present_note());
    row_gpu();

    opt_group(UI_MENU_GRP_OUTPUT);
    row_output_res();
    row_hud_width();
    static const UiTextId up[] = {UI_MENU_UPSCALER_FSR, UI_MENU_UPSCALER_BILINEAR};
    opt_choice("TOTK_UPSCALER", UI_MENU_UPSCALER, up, 2, UI_MENU_UPSCALER_DESC);
    opt_slider("TOTK_SHARPNESS", UI_MENU_SHARPNESS, 0, 100, UI_MENU_SHARPNESS_DESC, 5, "%.0f %%");
    static const UiTextId aspect[] = {UI_MENU_ASPECT_FIT, UI_MENU_ASPECT_STRETCH};
    opt_choice("TOTK_ASPECT", UI_MENU_ASPECT, aspect, 2, UI_MENU_ASPECT_DESC);
    static const UiTextId movie_aspect[] = {UI_MENU_MOVIE_ASPECT_KEEP, UI_MENU_MOVIE_ASPECT_STRETCH};
    opt_choice("TOTK_MOVIE_ASPECT", UI_MENU_MOVIE_ASPECT, movie_aspect, 2, UI_MENU_MOVIE_ASPECT_DESC);

    opt_end();
}

// Performance: how fast and how evenly frames come, and the tools that measure it. The profiler's own rows show only
// in the overlay's Pipeline view, the one they act on.
static void tab_performance(float scale) {
    opt_begin("##performance", scale);
    opt_group(UI_MENU_GRP_FRAMERATE);
    row_fps_limit();
    static const UiTextId frame_gen[] = {UI_MENU_FRAME_GEN_OFF, UI_MENU_FRAME_GEN_FSR3};
    opt_choice("TOTK_FRAME_GEN", UI_MENU_FRAME_GEN, frame_gen, 2, UI_MENU_FRAME_GEN_DESC);
    opt_toggle("TOTK_FRAME_QUEUE", UI_MENU_FRAME_QUEUE, UI_MENU_FRAME_QUEUE_DESC);
    static const UiTextId reflex[] = {UI_MENU_REFLEX_OFF, UI_MENU_REFLEX_AUTO, UI_MENU_REFLEX_ON, UI_MENU_REFLEX_BOOST};
    opt_choice("TOTK_REFLEX", UI_MENU_REFLEX, reflex, 4, UI_MENU_REFLEX_DESC);
    {   // TOTK_BG_FPS: the frame limit while the window is not in front (frame_rate.c frame_bg_period_ns)
        static const char *const vals[] = {"0", "10", "15", "20", "30"};
        const char *names[] = {menu_text(UI_MENU_BG_FPS_OFF), "10 FPS", "15 FPS", "20 FPS", menu_text(UI_MENU_FPS_30)};
        opt_choice_list("TOTK_BG_FPS", UI_MENU_BG_FPS, vals, names, 5, UI_MENU_BG_FPS_DESC);
    }
    {   // the frame limits of menus and cutscenes (fps_scene.c)
        static const char *const vals[] = {"0", "30", "45", "60", "90", "120"};
        const char *names[] = {menu_text(UI_MENU_FPS_SAME), menu_text(UI_MENU_FPS_30), "45 FPS", "60 FPS", "90 FPS", "120 FPS"};
        opt_choice_list("TOTK_MENU_FPS", UI_MENU_MENU_FPS, vals, names, 6, UI_MENU_MENU_FPS_DESC);
        opt_choice_list("TOTK_CUTSCENE_FPS", UI_MENU_CUTSCENE_FPS, vals, names, 6, UI_MENU_CUTSCENE_FPS_DESC);
    }
    static const UiTextId mode[] = {UI_MENU_MODE_DOCKED, UI_MENU_MODE_HANDHELD};
    opt_choice("TOTK_OPERATION_MODE", UI_MENU_OPERATION_MODE, mode, 2, UI_MENU_OPERATION_MODE_DESC);

    opt_group(UI_MENU_GRP_OVERLAY);
    static const UiTextId perf[] = {UI_MENU_PERF_OFF, UI_MENU_PERF_FPS, UI_MENU_PERF_FULL, UI_MENU_PERF_PIPELINE};
    opt_choice("TOTK_PERF_OVERLAY", UI_MENU_PERF_OVERLAY, perf, 4, UI_MENU_PERF_OVERLAY_DESC);
    if (!strcmp(cfg_value("TOTK_PERF_OVERLAY"), "pipeline")) {
        static const UiTextId pview[] = {UI_MENU_PROF_OPTIONS, UI_MENU_PROF_CALLS, UI_MENU_PROF_BOTH};
        opt_choice("TOTK_PROFILER_VIEW", UI_MENU_PROFILER_VIEW, pview, 3, UI_MENU_PROFILER_VIEW_DESC);
        if (opt_text_row("##prof_pin", menu_text(UI_MENU_PROF_PIN),
                         menu_text(vk_prof_has_baseline() ? UI_MENU_PROF_PINNED : UI_MENU_PROF_NOT_PINNED), "Ctrl+F10",
                         menu_text(UI_MENU_PROF_PIN_DESC), false) == 2) {
            menu_prof_pin_baseline();
        }
        if (opt_text_row("##prof_csv", menu_text(UI_MENU_PROF_EXPORT), menu_text(UI_MENU_PROF_EXPORT_NOW), "Alt+F10",
                         menu_text(UI_MENU_PROF_EXPORT_DESC), false) == 2) {
            menu_prof_export_csv();
        }
    }
    {
        char bval[48];
        if (bench_is_active()) {
            snprintf(bval, sizeof bval, "%s (%.0f/%.0f s)", menu_text(UI_MENU_BENCH_STOP),
                     bench_elapsed_s(), bench_target_s());
        } else {
            snprintf(bval, sizeof bval, "%s", menu_text(UI_MENU_BENCH_START));
        }
        if (opt_text_row("##bench_run", menu_text(UI_MENU_BENCH_RUN), bval, "Ctrl+F11",
                         menu_text(UI_MENU_BENCH_RUN_DESC), false) == 2) {
            menu_bench_toggle();
        }
    }
    if (bench_flight_supported()) {   // bench_flight.c
        static const char *const places[] = {"all", "kakariko", "lookout-landing", "faron-forest"};
        const char *names[] = {menu_text(UI_MENU_BENCH_FLIGHT_ALL), menu_text(UI_BENCH_PLACE_KAKARIKO),
                               menu_text(UI_BENCH_PLACE_LANDING), menu_text(UI_BENCH_PLACE_FOREST)};
        opt_choice_list("TOTK_BENCH_FLIGHT", UI_MENU_BENCH_FLIGHT, places, names, 4, UI_MENU_BENCH_FLIGHT_DESC);
        opt_toggle("TOTK_BENCH_LOOP", UI_MENU_BENCH_LOOP, UI_MENU_BENCH_LOOP_DESC);
        char now[128];
        bench_flight_status(now, sizeof now);
        if (opt_text_row("##bench_flight", menu_text(UI_MENU_BENCH_FLIGHT_RUN),
                         *now ? now : menu_text(UI_MENU_BENCH_FLIGHT_START), nullptr,
                         menu_text(UI_MENU_BENCH_FLIGHT_RUN_DESC), false) == 2 &&
            bench_flight_toggle() && !*now)
            set_open(0);   // the menu would stand in the pictures
    }
    opt_end();
}

// The 3D scene's upscaler and render scale (Image quality's first group): the scale shown is the one in effect.
static void rows_upscaling(void) {
    opt_group(UI_MENU_GRP_UPSCALING);
    const char *engine = row_scene_upscaler();
    if (strcmp(engine, "off")) {   // the mode serves both engines
        static const UiTextId dlss[] = {UI_MENU_DLSS_DLAA, UI_MENU_DLSS_QUALITY, UI_MENU_DLSS_BALANCED,
                                        UI_MENU_DLSS_PERFORMANCE, UI_MENU_DLSS_ULTRA};
        opt_choice("TOTK_DLSS", UI_MENU_DLSS, dlss, 5, UI_MENU_DLSS_DESC);
    }
    if (!strcmp(engine, "fsr3") || !strcmp(engine, "fsr4"))   // FSR's own sharpening (vk_dlaa.c fsr_evaluate)
        opt_slider("TOTK_FSR_SHARPNESS", UI_MENU_FSR_SHARPNESS, 0, 100, UI_MENU_FSR_SHARPNESS_DESC, 5, "%.0f %%");
    if (!strcmp(engine, "dlss")) {   // DLSS's model, its characters' mask and its other switches (FSR has none)
        static const UiTextId preset[] = {UI_MENU_DLSS_PRESET_DEFAULT, UI_MENU_DLSS_PRESET_K, UI_MENU_DLSS_PRESET_J,
                                          UI_MENU_DLSS_PRESET_M, UI_MENU_DLSS_PRESET_L};   // cfg.c's order
        opt_choice("TOTK_DLSS_PRESET", UI_MENU_DLSS_PRESET, preset, 5, UI_MENU_DLSS_PRESET_DESC);
        static const UiTextId chars[] = {UI_MENU_DLSS_CHARS_OFF, UI_MENU_DLSS_CHARS_LIGHT, UI_MENU_DLSS_CHARS_MEDIUM,
                                         UI_MENU_DLSS_CHARS_FULL};
        opt_choice("TOTK_DLSS_CHAR_MASK", UI_MENU_DLSS_CHARS, chars, 4, UI_MENU_DLSS_CHARS_DESC);
        opt_toggle("TOTK_DLSS_FIXED_EXPOSURE", UI_MENU_DLSS_FIXED_EXPOSURE, UI_MENU_DLSS_FIXED_EXPOSURE_DESC);
        opt_toggle("TOTK_DLAA_EFFECTS_AFTER", UI_MENU_DLAA_EFFECTS_AFTER, UI_MENU_DLAA_EFFECTS_AFTER_DESC);
    }
    row_render_scale();
    opt_toggle("TOTK_DYNAMIC_RES", UI_MENU_DYNAMIC_RES, UI_MENU_DYNAMIC_RES_DESC);
}

// Textures and distance (Image quality's last group): filtering, detail levels and how far things are drawn.
static void rows_textures(void) {
    opt_group(UI_MENU_GRP_TEXTURES);
    static const char *const aniso[] = {"game", "2", "4", "8", "16"};
    const char *aniso_names[] = {menu_text(UI_MENU_ANISO_GAME), "2x", "4x", "8x", "16x"};
    opt_choice_list("TOTK_ANISO", UI_MENU_ANISO, aniso, aniso_names, 5, UI_MENU_ANISO_DESC);
    static const char *const lodv[] = {"-1", "-0.75", "-0.5", "-0.25", "0", "0.25", "0.5", "0.75", "1"};
    static const char *const lodn[] = {"-1.00 (sharpest)", "-0.75", "-0.50", "-0.25", "0.00 (game's own)",
                                     "+0.25", "+0.50", "+0.75", "+1.00 (softest)"};
    opt_choice_list("TOTK_LOD_BIAS", UI_MENU_LOD_BIAS, lodv, lodn, 9, UI_MENU_LOD_BIAS_DESC);
    row_draw_distance();
    row_grass_range();
    opt_toggle("TOTK_LOD_STEADY", UI_MENU_LOD_STEADY, UI_MENU_LOD_STEADY_DESC);
}

// The effects laid over the scene and the finished picture (vk_exposure.c, vk_post.c).
static void rows_picture(void) {
    opt_slider("TOTK_WATERCOLOR", UI_MENU_WATERCOLOR, 0, 16, UI_MENU_WATERCOLOR_DESC, 1, "%.0f px");
    if (cfg_double("TOTK_WATERCOLOR") > 0)
        opt_slider("TOTK_WATERCOLOR_EDGES", UI_MENU_WATERCOLOR_EDGES, 0, 100, UI_MENU_WATERCOLOR_EDGES_DESC, 5, "%.0f %%");
    opt_slider("TOTK_DEPTH_COLOR", UI_MENU_DEPTH_COLOR, 0, 100, UI_MENU_DEPTH_COLOR_DESC, 5, "%.0f %%");
    if (cfg_double("TOTK_DEPTH_COLOR") > 0) {
        opt_slider("TOTK_DEPTH_COLOR_RANGE", UI_MENU_DEPTH_COLOR_RANGE, 0, 100, UI_MENU_DEPTH_COLOR_RANGE_DESC, 0.5f, "%.1f m");
        opt_slider("TOTK_DEPTH_COLOR_BLEND", UI_MENU_DEPTH_COLOR_BLEND, 0, 100, UI_MENU_DEPTH_COLOR_BLEND_DESC, 0.5f, "%.1f m");
        opt_slider("TOTK_DEPTH_COLOR_DARKEN", UI_MENU_DEPTH_COLOR_DARKEN, 0, 100, UI_MENU_DEPTH_COLOR_DARKEN_DESC, 5, "%.0f %%");
    }
    opt_slider("TOTK_DEPTH_FOG", UI_MENU_DEPTH_FOG, 0, 100, UI_MENU_DEPTH_FOG_DESC, 5, "%.0f %%");
    if (cfg_double("TOTK_DEPTH_FOG") > 0) {
        opt_slider("TOTK_DEPTH_FOG_START", UI_MENU_DEPTH_FOG_START, 0, 500, UI_MENU_DEPTH_FOG_START_DESC, 0.5f, "%.1f m");
        opt_slider("TOTK_DEPTH_FOG_END", UI_MENU_DEPTH_FOG_END, 0, 2000, UI_MENU_DEPTH_FOG_END_DESC, 5, "%.0f m");
        opt_toggle("TOTK_DEPTH_FOG_CUTOFF", UI_MENU_DEPTH_FOG_CUTOFF, UI_MENU_DEPTH_FOG_CUTOFF_DESC);
        opt_toggle("TOTK_DEPTH_FOG_FOCUS", UI_MENU_DEPTH_FOG_FOCUS, UI_MENU_DEPTH_FOG_FOCUS_DESC);
        const char *fc = cfg_value("TOTK_DEPTH_FOG_COLOR");
        char hex[16];
        if (opt_color_row("##depth_fog_color", UI_MENU_DEPTH_FOG_COLOR, UI_MENU_DEPTH_FOG_COLOR_DESC,
                          (ImU32)strtoul(*fc == '#' ? fc + 1 : fc, nullptr, 16), hex, sizeof hex)) {
            uint32_t v;
            if (menu_palette_parse_one(hex, &v)) {
                snprintf(hex, sizeof hex, "#%06X", v & 0xFFFFFFu);
                cfg_set("TOTK_DEPTH_FOG_COLOR", hex);
                opt_save_soon();
            }
        }
    }
    if (opt_button("##depth_fog_green", UI_MENU_DEPTH_FOG_GREEN, UI_MENU_DEPTH_FOG_GREEN_DESC)) {
        static const char *const set[][2] = {{"TOTK_DEPTH_FOG", "100"},     {"TOTK_DEPTH_FOG_CUTOFF", "1"},
                                             {"TOTK_DEPTH_FOG_FOCUS", "1"}, {"TOTK_DEPTH_FOG_START", "2"},
                                             {"TOTK_DEPTH_FOG_COLOR", "#00B140"}};
        for (const auto &kv : set) cfg_set(kv[0], kv[1]);
        opt_save_soon();
    }
    static const UiTextId depth_views[] = {UI_MENU_GTAO_OFF, UI_MENU_DEPTH_VIEW_DISTANCE, UI_MENU_DEPTH_VIEW_RANGES};
    opt_choice("TOTK_DEPTH_VIEW", UI_MENU_DEPTH_VIEW, depth_views, 3, UI_MENU_DEPTH_VIEW_DESC);
    opt_slider("TOTK_AUTO_EXPOSURE", UI_MENU_AUTO_EXPOSURE, 0, 100, UI_MENU_AUTO_EXPOSURE_DESC, 5, "%.0f %%");
    if (cfg_double("TOTK_AUTO_EXPOSURE") > 0) {
        opt_slider("TOTK_AUTO_EXPOSURE_TIME", UI_MENU_AUTO_EXPOSURE_TIME, 0.1f, 10, UI_MENU_AUTO_EXPOSURE_TIME_DESC, 0.1f, "%.1f s");
        opt_slider("TOTK_AUTO_EXPOSURE_DARKEN", UI_MENU_AUTO_EXPOSURE_DARKEN, 0, 6, UI_MENU_AUTO_EXPOSURE_DARKEN_DESC, 0.25f, "%.2f EV");
        opt_slider("TOTK_AUTO_EXPOSURE_BRIGHTEN", UI_MENU_AUTO_EXPOSURE_BRIGHTEN, 0, 6, UI_MENU_AUTO_EXPOSURE_BRIGHTEN_DESC, 0.25f, "%.2f EV");
    }
}

// The selected placed light's place: three rows that move it along the camera's axes from where it was when it was chosen.
// Turning the camera makes where it is now the new start, so "left" stays the picture's left.
static void rows_light_place(const WLightInfo &l) {
    static uint32_t of;
    static float from[3], put[3], ahead[3], by[3];   // by: right, up, away (m)
    float eye[3], dir[3];
    if (!gfx_camera_view(eye, dir)) dir[0] = 0, dir[1] = 0, dir[2] = -1;
    const float turned = dir[0] * ahead[0] + dir[1] * ahead[1] + dir[2] * ahead[2];
    // moved by something else (Bring the light here), another light, or the camera turned by more than about 5 degrees
    if (of != l.serial || memcmp(put, l.pos, sizeof put) || turned < 0.996f) {
        of = l.serial;
        memcpy(from, l.pos, sizeof from), memcpy(put, l.pos, sizeof put), memcpy(ahead, dir, sizeof ahead);
        by[0] = by[1] = by[2] = 0;
    }
    bool moved = opt_slider_text("##wlight_side", menu_text(UI_MENU_WLIGHT_SIDE), &by[0], 0, -10, 10,
                                 menu_text(UI_MENU_WLIGHT_SIDE_DESC), 0.1f, "%+.1f m");
    moved |= opt_slider_text("##wlight_height", menu_text(UI_MENU_WLIGHT_HEIGHT), &by[1], 0, -10, 10,
                             menu_text(UI_MENU_WLIGHT_HEIGHT_DESC), 0.1f, "%+.1f m");
    moved |= opt_slider_text("##wlight_ahead", menu_text(UI_MENU_WLIGHT_AHEAD), &by[2], 0, -10, 10,
                             menu_text(UI_MENU_WLIGHT_AHEAD_DESC), 0.1f, "%+.1f m");
    if (!moved) return;
    // level axes, so a camera that looks down still moves the light along the ground
    float flat = hypotf(ahead[0], ahead[2]), fx = 0, fz = -1;
    if (flat > 1e-3f) fx = ahead[0] / flat, fz = ahead[2] / flat;
    put[0] = from[0] - fz * by[0] + fx * by[2], put[1] = from[1] + by[1], put[2] = from[2] + fx * by[0] + fz * by[2];
    vk_wlight_move(l.serial, put);
}

// The lights the player sets down (vk_wlight.c). The settings are the look of the light chosen in the first list, or with
// none chosen of the next one placed; vk_wlight_menu_sync carries them over.
static void rows_placed_lights(float scale) {
    opt_group(UI_MENU_GRP_WLIGHT);
    opt_toggle("TOTK_WORLD_LIGHTS", UI_MENU_WLIGHT, UI_MENU_WLIGHT_DESC);
    if (!strcmp(cfg_value("TOTK_WORLD_LIGHTS"), "0")) return;

    vk_wlight_menu_sync();
    static WLightInfo l[WLIGHT_MAX];
    static char names[WLIGHT_MAX][64];
    const char *shown[WLIGHT_MAX + 1] = {menu_text(UI_MENU_WLIGHT_NEXT)};
    const int n = vk_wlight_all(l);
    const uint32_t selected = vk_wlight_selected();
    float eye[3], dir[3];
    const bool cam = gfx_camera_view(eye, dir) != 0;
    int at = 0;
    for (int i = 0; i < n; i++) {
        const float d = cam ? hypotf(hypotf(l[i].pos[0] - eye[0], l[i].pos[1] - eye[1]), l[i].pos[2] - eye[2]) : 0;
        snprintf(names[i], sizeof names[i], menu_text(l[i].look.spot ? UI_MENU_WLIGHT_NAME_SPOT : UI_MENU_WLIGHT_NAME_LAMP),
                 i + 1, (double)d);
        shown[i + 1] = names[i];
        if (l[i].serial == selected) at = i + 1;
    }
    static char count[48];
    snprintf(count, sizeof count, menu_text(UI_MENU_WLIGHT_COUNT), n);
    if (opt_button("##wlight_place", UI_MENU_WLIGHT_PLACE, UI_MENU_WLIGHT_PLACE_DESC, count)) vk_wlight_place();
    int pick = at;
    opt_pick_text("##wlight_pick", menu_text(UI_MENU_WLIGHT_PICK), shown, n + 1, &pick, menu_text(UI_MENU_WLIGHT_PICK_DESC));
    if (pick != at) vk_wlight_select(pick ? l[pick - 1].serial : 0);   // the settings are its own from the next frame on

    static const UiTextId shapes[] = {UI_MENU_WLIGHT_LAMP, UI_MENU_WLIGHT_SPOT};
    opt_choice("TOTK_WORLD_LIGHT_SHAPE", UI_MENU_WLIGHT_SHAPE, shapes, 2, UI_MENU_WLIGHT_SHAPE_DESC);
    opt_slider("TOTK_WORLD_LIGHT_BRIGHTNESS", UI_MENU_WLIGHT_BRIGHT, 5, 1000, UI_MENU_WLIGHT_BRIGHT_DESC, 5, "%.0f %%");
    opt_slider("TOTK_WORLD_LIGHT_RADIUS", UI_MENU_WLIGHT_RADIUS, 1, 100, UI_MENU_WLIGHT_RADIUS_DESC, 1, "%.0f m");
    opt_toggle("TOTK_WORLD_LIGHT_SHADOWS", UI_MENU_WLIGHT_SHADOWS, UI_MENU_WLIGHT_SHADOWS_DESC);
    opt_toggle("TOTK_WORLD_LIGHT_GLOW", UI_MENU_WLIGHT_GLOW, UI_MENU_WLIGHT_GLOW_DESC);

    uint32_t rgb = vk_wlight_color(cfg_value("TOTK_WORLD_LIGHT_COLOR"));
    char hex[16];
    bool colored = opt_color_row("TOTK_WORLD_LIGHT_COLOR", UI_MENU_WLIGHT_COLOR, UI_MENU_WLIGHT_COLOR_DESC, rgb, hex, sizeof hex) &&
                   menu_palette_parse_one(hex, &rgb);
    static ColorPicker picker;
    const ColorPickerRows rows = {
        "##wlight_field", "##wlight_lightness", "##wlight_vivid", "##wlight_hue",
        menu_text(UI_MENU_WLIGHT_FIELD), menu_text(UI_MENU_WLIGHT_FIELD_DESC),
        menu_text(UI_MENU_WLIGHT_LIGHTNESS), menu_text(UI_MENU_WLIGHT_LIGHTNESS_DESC),
        menu_text(UI_MENU_WLIGHT_VIVID), menu_text(UI_MENU_WLIGHT_VIVID_DESC),
        menu_text(UI_MENU_WLIGHT_HUE), menu_text(UI_MENU_WLIGHT_HUE_DESC),
        93, 100, 77,   // the default #FFE5BF
        40, nullptr};
    colored |= color_picker(&picker, rows, &rgb, scale);
    if (colored) {
        snprintf(hex, sizeof hex, "#%06X", (unsigned)rgb & 0xFFFFFFu);
        cfg_set("TOTK_WORLD_LIGHT_COLOR", hex);
        opt_save_soon();
    }

    static const UiTextId aims[] = {UI_MENU_WLIGHT_AIM_CAMERA, UI_MENU_WLIGHT_AIM_DOWN, UI_MENU_WLIGHT_AIM_CHARACTER,
                                    UI_MENU_WLIGHT_AIM_KEEP};
    if (!strcmp(cfg_value("TOTK_WORLD_LIGHT_SHAPE"), "spot")) {
        opt_choice("TOTK_WORLD_LIGHT_AIM", UI_MENU_WLIGHT_AIM, aims, 4, UI_MENU_WLIGHT_AIM_DESC);
        if (opt_button("##wlight_point_camera", UI_MENU_WLIGHT_POINT_CAMERA, UI_MENU_WLIGHT_POINT_CAMERA_DESC)) vk_wlight_point(0);
        if (at && opt_button("##wlight_point_character", UI_MENU_WLIGHT_POINT_CHARACTER, UI_MENU_WLIGHT_POINT_CHARACTER_DESC))
            vk_wlight_point(1);
        opt_toggle("TOTK_WORLD_LIGHT_FOLLOW", UI_MENU_WLIGHT_FOLLOW, UI_MENU_WLIGHT_FOLLOW_DESC);
        opt_slider("TOTK_WORLD_LIGHT_HEADING", UI_MENU_WLIGHT_HEADING, 0, 360, UI_MENU_WLIGHT_HEADING_DESC, 1, "%.0f\xC2\xB0");
        opt_slider("TOTK_WORLD_LIGHT_TILT", UI_MENU_WLIGHT_TILT, -90, 90, UI_MENU_WLIGHT_TILT_DESC, 1, "%.0f\xC2\xB0");
        opt_slider("TOTK_WORLD_LIGHT_CONE", UI_MENU_WLIGHT_CONE, 5, 170, UI_MENU_WLIGHT_CONE_DESC, 1, "%.0f\xC2\xB0");
        opt_slider("TOTK_WORLD_LIGHT_SOFTNESS", UI_MENU_WLIGHT_SOFTNESS, 0, 100, UI_MENU_WLIGHT_SOFTNESS_DESC, 5, "%.0f %%");
    }

    if (at) {
        rows_light_place(l[at - 1]);
        if (opt_button("##wlight_here", UI_MENU_WLIGHT_HERE, UI_MENU_WLIGHT_HERE_DESC)) vk_wlight_here(selected);
        if (opt_button("##wlight_copy", UI_MENU_WLIGHT_COPY, UI_MENU_WLIGHT_COPY_DESC)) vk_wlight_copy(selected);
        if (opt_button("##wlight_remove", UI_MENU_WLIGHT_REMOVE, UI_MENU_WLIGHT_REMOVE_DESC)) vk_wlight_remove(selected);
    }
    if (opt_button("##wlight_clear", UI_MENU_WLIGHT_CLEAR, UI_MENU_WLIGHT_CLEAR_DESC)) vk_wlight_clear();
}

// Lighting: what decides how shadows, ambient light, reflections and rays are worked out. These rows used to end the
// Screen tab, behind the resolution and scaling rows, which is why finding the ray tracing switch took a scroll.
static void tab_lighting(float scale) {
    opt_begin("##lighting", scale);

    // a state of this run, not a setting (fx_bypass.c): the toast stays away, the row shows it
    if (opt_toggle_text("##fx_bypass", menu_text(UI_MENU_FX_BYPASS), menu_text(UI_MENU_FX_BYPASS_DESC),
                        cfg_effects_bypass() != 0))
        cfg_effects_bypass_set(!cfg_effects_bypass());

    opt_group(UI_MENU_GRP_SHADOWS);
    row_shadow_res();
    row_shadow_scale();
    row_shadow_range();
    opt_slider("TOTK_PCSS", UI_MENU_PCSS, 0, 200, UI_MENU_PCSS_DESC, 10, "%.0f %%");
    opt_slider("TOTK_CONTACT_SHADOWS", UI_MENU_CONTACT_SHADOWS, 0, 100, UI_MENU_CONTACT_SHADOWS_DESC, 10, "%.0f %%");

    opt_group(UI_MENU_GRP_AO);
    static const UiTextId gtao_q[] = {UI_MENU_GTAO_OFF, UI_MENU_GTAO_LOW, UI_MENU_GTAO_MED, UI_MENU_GTAO_HIGH, UI_MENU_GTAO_ULTRA};
    opt_choice("TOTK_GTAO_QUALITY", UI_MENU_GTAO_Q, gtao_q, 5, UI_MENU_GTAO_Q_DESC);
    if (strcmp(cfg_stored("TOTK_GTAO_QUALITY"), "off")) {
        opt_slider("TOTK_GTAO_STRENGTH", UI_MENU_GTAO_STR, 0, 200, UI_MENU_GTAO_STR_DESC, 10, "%.0f %%");
        opt_slider("TOTK_GTAO_RADIUS", UI_MENU_GTAO_RAD, 0.2f, 4.0f, UI_MENU_GTAO_RAD_DESC, 0.1f, "%.1f m");
    }
    opt_slider("TOTK_GAME_AO", UI_MENU_GAME_AO, 0, 100, UI_MENU_GAME_AO_DESC, 10, "%.0f %%");

    opt_group(UI_MENU_GRP_SSR);
    static const UiTextId rt_q[] = {UI_MENU_GTAO_OFF, UI_MENU_GTAO_LOW, UI_MENU_GTAO_MED, UI_MENU_GTAO_HIGH};
    opt_choice("TOTK_SSR_QUALITY", UI_MENU_SSR_Q, rt_q, 4, UI_MENU_SSR_Q_DESC);
    if (strcmp(cfg_stored("TOTK_SSR_QUALITY"), "off"))
        opt_slider("TOTK_SSR_STRENGTH", UI_MENU_SSR_STR, 0, 100, UI_MENU_SSR_STR_DESC, 5, "%.0f %%");

    opt_group(UI_MENU_GRP_SSGI);
    opt_choice("TOTK_SSGI_QUALITY", UI_MENU_SSGI_Q, rt_q, 4, UI_MENU_SSGI_Q_DESC);
    if (strcmp(cfg_stored("TOTK_SSGI_QUALITY"), "off"))
        opt_slider("TOTK_SSGI_BOUNCE", UI_MENU_SSGI_BOUNCE, 0, 200, UI_MENU_SSGI_BOUNCE_DESC, 10, "%.0f %%");

    opt_group(UI_MENU_GRP_ATMOS);
    opt_slider("TOTK_SUN_SHAFTS", UI_MENU_SUN_SHAFTS, 0, 100, UI_MENU_SUN_SHAFTS_DESC, 10, "%.0f %%");
    opt_slider("TOTK_LIGHT_BEAMS", UI_MENU_LIGHT_BEAMS, 0, 100, UI_MENU_LIGHT_BEAMS_DESC, 10, "%.0f %%");
    opt_slider("TOTK_MOTION_BLUR", UI_MENU_MOTION_BLUR, 0, 100, UI_MENU_MOTION_BLUR_DESC, 10, "%.0f %%");
    if (cfg_double("TOTK_MOTION_BLUR") > 0)
        opt_toggle("TOTK_MOTION_BLUR_OBJECTS", UI_MENU_MOTION_BLUR_OBJECTS, UI_MENU_MOTION_BLUR_OBJECTS_DESC);
    opt_toggle("TOTK_HIDE_LENS_FLARE", UI_MENU_HIDE_LENS_FLARE, UI_MENU_HIDE_LENS_FLARE_DESC);
    if (!cfg_bool("TOTK_HIDE_LENS_FLARE"))
        opt_slider("TOTK_LENS_FLARE", UI_MENU_LENS_FLARE, 0, 300, UI_MENU_LENS_FLARE_DESC, 10, "%.0f %%");
    rows_picture();

    // vk_wet.c: rain on the world's surfaces
    opt_group(UI_MENU_GRP_WET);
    opt_slider("TOTK_WET_SURFACES", UI_MENU_WET, 0, 100, UI_MENU_WET_DESC, 10, "%.0f %%");
    if (cfg_double("TOTK_WET_SURFACES") > 0) {
        opt_slider("TOTK_WET_PUDDLES", UI_MENU_WET_PUDDLES, 0, 100, UI_MENU_WET_PUDDLES_DESC, 10, "%.0f %%");
        opt_slider("TOTK_WET_ALWAYS", UI_MENU_WET_ALWAYS, 0, 100, UI_MENU_WET_ALWAYS_DESC, 10, "%.0f %%");
    }

    // vk_water.c: the sea, lakes and rivers
    opt_group(UI_MENU_GRP_WATER);
    opt_slider("TOTK_WATER_WAVES", UI_MENU_WATER_WAVES, 0, 100, UI_MENU_WATER_WAVES_DESC, 10, "%.0f %%");
    opt_slider("TOTK_WATER_CLARITY", UI_MENU_WATER_CLARITY, 0, 100, UI_MENU_WATER_CLARITY_DESC, 10, "%.0f %%");
    opt_slider("TOTK_WATER_TINT", UI_MENU_WATER_TINT, 0, 100, UI_MENU_WATER_TINT_DESC, 10, "%.0f %%");
    if (cfg_double("TOTK_WATER_TINT") > 0) {
        static const UiTextId wt_col[] = {UI_MENU_WATER_TURQUOISE, UI_MENU_WLIGHT_BLUE, UI_MENU_WLIGHT_GREEN,
                                          UI_MENU_WATER_BROWN, UI_MENU_WLIGHT_PURPLE, UI_MENU_WLIGHT_RED};
        opt_choice("TOTK_WATER_TINT_COLOR", UI_MENU_WATER_TINT_COLOR, wt_col, 6, UI_MENU_WATER_TINT_COLOR_DESC);
    }
    opt_slider("TOTK_WATER_CAUSTICS", UI_MENU_WATER_CAUSTICS, 0, 100, UI_MENU_WATER_CAUSTICS_DESC, 10, "%.0f %%");
    opt_slider("TOTK_WATER_FOAM", UI_MENU_WATER_FOAM, 0, 100, UI_MENU_WATER_FOAM_DESC, 10, "%.0f %%");
    opt_slider("TOTK_WATER_GLOW", UI_MENU_WATER_GLOW, 0, 100, UI_MENU_WATER_GLOW_DESC, 10, "%.0f %%");
    opt_slider("TOTK_WATER_RAIN", UI_MENU_WATER_RAIN, 0, 100, UI_MENU_WATER_RAIN_DESC, 10, "%.0f %%");

    rows_placed_lights(scale);

    // vk_vfog.c: our own fog, walked through and lit
    opt_group(UI_MENU_GRP_VFOG);
    opt_slider("TOTK_VFOG", UI_MENU_VFOG, 0, 100, UI_MENU_VFOG_DESC, 5, "%.0f %%");
    if (cfg_double("TOTK_VFOG") > 0) {
        opt_slider("TOTK_VFOG_HEIGHT", UI_MENU_VFOG_HEIGHT, 2, 300, UI_MENU_VFOG_HEIGHT_DESC, 2, "%.0f m");
        opt_slider("TOTK_VFOG_START", UI_MENU_VFOG_START, 0, 200, UI_MENU_VFOG_START_DESC, 5, "%.0f m");
        opt_slider("TOTK_VFOG_SUN", UI_MENU_VFOG_SUN, 0, 300, UI_MENU_VFOG_SUN_DESC, 10, "%.0f %%");
        opt_slider("TOTK_VFOG_LAMPS", UI_MENU_VFOG_LAMPS, 0, 300, UI_MENU_VFOG_LAMPS_DESC, 10, "%.0f %%");
        opt_slider("TOTK_VFOG_TINT", UI_MENU_VFOG_TINT, 0, 100, UI_MENU_VFOG_TINT_DESC, 5, "%.0f %%");
        opt_slider("TOTK_VFOG_HUE", UI_MENU_VFOG_HUE, 0, 360, UI_MENU_VFOG_HUE_DESC, 10, "%.0f");
    }

    // vk_skycolor.c: the sky and its haze
    opt_group(UI_MENU_GRP_SKYCOLOR);
    opt_slider("TOTK_SKY_BRIGHTNESS", UI_MENU_SKY_BRIGHT, 0, 400, UI_MENU_SKY_BRIGHT_DESC, 5, "%.0f %%");
    opt_slider("TOTK_SKY_SATURATION", UI_MENU_SKY_SAT, 0, 300, UI_MENU_SKY_SAT_DESC, 5, "%.0f %%");
    opt_slider("TOTK_SKY_TINT", UI_MENU_SKY_TINT, 0, 100, UI_MENU_SKY_TINT_DESC, 5, "%.0f %%");
    if (cfg_double("TOTK_SKY_TINT") > 0)
        opt_slider("TOTK_SKY_HUE", UI_MENU_SKY_HUE, 0, 360, UI_MENU_SKY_HUE_DESC, 10, "%.0f");

    // vk_skycolor.c: sunlight and the light in the shade
    opt_group(UI_MENU_GRP_ENVCOLOR);
    opt_slider("TOTK_ENV_BRIGHTNESS", UI_MENU_ENV_BRIGHT, 0, 400, UI_MENU_ENV_BRIGHT_DESC, 5, "%.0f %%");
    opt_slider("TOTK_ENV_SATURATION", UI_MENU_ENV_SAT, 0, 300, UI_MENU_ENV_SAT_DESC, 5, "%.0f %%");
    opt_slider("TOTK_ENV_TINT", UI_MENU_ENV_TINT, 0, 100, UI_MENU_ENV_TINT_DESC, 5, "%.0f %%");
    if (cfg_double("TOTK_ENV_TINT") > 0)
        opt_slider("TOTK_ENV_HUE", UI_MENU_ENV_HUE, 0, 360, UI_MENU_ENV_HUE_DESC, 10, "%.0f");

    // vk_particles.c, vk_rain_lens.c: what drifts in the air and the water of the rain; 0 = that one is off
    opt_group(UI_MENU_GRP_PARTICLES);
    static const UiTextId part_when[] = {UI_MENU_PART_AUTO, UI_MENU_PART_ALWAYS};
    opt_choice("TOTK_PARTICLES_WHEN", UI_MENU_PART_WHEN, part_when, 2, UI_MENU_PART_WHEN_DESC);
    opt_slider("TOTK_PARTICLES_FIREFLIES", UI_MENU_PART_FIREFLIES, 0, 200, UI_MENU_PART_FIREFLIES_DESC, 10, "%.0f %%");
    opt_slider("TOTK_PARTICLES_BUTTERFLIES", UI_MENU_PART_BUTTERFLIES, 0, 200, UI_MENU_PART_BUTTERFLIES_DESC, 10, "%.0f %%");
    opt_slider("TOTK_PARTICLES_LEAVES", UI_MENU_PART_LEAVES, 0, 200, UI_MENU_PART_LEAVES_DESC, 10, "%.0f %%");
    opt_slider("TOTK_PARTICLES_ASH", UI_MENU_PART_ASH, 0, 200, UI_MENU_PART_ASH_DESC, 10, "%.0f %%");
    opt_slider("TOTK_PARTICLES_SNOW", UI_MENU_PART_SNOW, 0, 200, UI_MENU_PART_SNOW_DESC, 10, "%.0f %%");
    opt_slider("TOTK_RAIN_LENS", UI_MENU_RAIN_LENS, 0, 200, UI_MENU_RAIN_LENS_DESC, 10, "%.0f %%");
    opt_slider("TOTK_RAIN_DRIPS", UI_MENU_RAIN_DRIPS, 0, 200, UI_MENU_RAIN_DRIPS_DESC, 10, "%.0f %%");

    // vk_emitters.c: the spots the player sets down. The "new spot" rows are what the next one placed gets
    opt_group(UI_MENU_GRP_EMITTER);
    opt_toggle("TOTK_EMITTERS", UI_MENU_EMITTER, UI_MENU_EMITTER_DESC);
    if (strcmp(cfg_value("TOTK_EMITTERS"), "0")) {
        static const UiTextId em_kind[] = {UI_MENU_PART_FIREFLIES, UI_MENU_PART_BUTTERFLIES, UI_MENU_PART_LEAVES,
                                           UI_MENU_EMITTER_EMBERS, UI_MENU_PART_SNOW, UI_MENU_EMITTER_SPARKLES};
        opt_choice("TOTK_EMITTER_KIND", UI_MENU_EMITTER_KIND, em_kind, 6, UI_MENU_EMITTER_KIND_DESC);
        opt_slider("TOTK_EMITTER_AMOUNT", UI_MENU_EMITTER_AMOUNT, 10, 300, UI_MENU_EMITTER_AMOUNT_DESC, 10, "%.0f %%");
        opt_slider("TOTK_EMITTER_RADIUS", UI_MENU_EMITTER_RADIUS, 1, 20, UI_MENU_EMITTER_RADIUS_DESC, 1, "%.0f m");
        static char em_count[48];
        snprintf(em_count, sizeof em_count, menu_text(UI_MENU_EMITTER_COUNT), vk_emitters_count());
        if (opt_button("##emitter_place", UI_MENU_EMITTER_PLACE, UI_MENU_EMITTER_PLACE_DESC, em_count)) vk_emitters_hotkey();
        if (opt_button("##emitter_clear", UI_MENU_EMITTER_CLEAR, UI_MENU_EMITTER_CLEAR_DESC)) vk_emitters_clear();
    }

    // scenery.c: the game's own fog, light and cloud tables, changed when romfs.c serves them at start
    opt_group(UI_MENU_GRP_SCENERY);
    // vk_frame.c: the fog rows of the game's light block, scaled as each frame's uniforms are taken; live
    opt_slider("TOTK_FOG", UI_MENU_SCENERY_FOG, 0, 400, UI_MENU_SCENERY_FOG_DESC, 5, "%.0f %%");
    opt_text(UI_MENU_SCENERY_NOTE);
    opt_slider("TOTK_SCENERY_SKY_FOG", UI_MENU_SCENERY_SKY_FOG, 25, 400, UI_MENU_SCENERY_SKY_FOG_DESC, 5, "%.0f %%");
    opt_slider("TOTK_SCENERY_CAVE_FOG", UI_MENU_SCENERY_CAVE_FOG, 0, 300, UI_MENU_SCENERY_CAVE_FOG_DESC, 5, "%.0f %%");
    opt_toggle("TOTK_SCENERY_INDOOR_FOG", UI_MENU_SCENERY_INDOOR_FOG, UI_MENU_SCENERY_INDOOR_FOG_DESC);
    opt_slider("TOTK_SCENERY_BLOOM", UI_MENU_SCENERY_BLOOM, 0, 300, UI_MENU_SCENERY_BLOOM_DESC, 5, "%.0f %%");
    opt_slider("TOTK_SCENERY_DAY_LIGHT", UI_MENU_SCENERY_DAY_LIGHT, 50, 200, UI_MENU_SCENERY_DAY_LIGHT_DESC, 5, "%.0f %%");
    opt_slider("TOTK_SCENERY_NIGHT_LIGHT", UI_MENU_SCENERY_NIGHT_LIGHT, 10, 200, UI_MENU_SCENERY_NIGHT_LIGHT_DESC, 5,
               "%.0f %%");
    opt_slider("TOTK_SCENERY_CAVE_LIGHT", UI_MENU_SCENERY_CAVE_LIGHT, 10, 200, UI_MENU_SCENERY_CAVE_LIGHT_DESC, 5,
               "%.0f %%");
    opt_slider("TOTK_SCENERY_GLOW", UI_MENU_SCENERY_GLOW, 25, 300, UI_MENU_SCENERY_GLOW_DESC, 5, "%.0f %%");
    opt_slider("TOTK_SCENERY_GLOW_REACH", UI_MENU_SCENERY_GLOW_REACH, 50, 400, UI_MENU_SCENERY_GLOW_REACH_DESC, 10, "%.0f %%");

    opt_group(UI_MENU_GRP_CLOUDS);
    // vk_skycolor.c: the environment block's number for the game's cloud map; live
    opt_slider("TOTK_CLOUD_SHADOWS", UI_MENU_CLOUD_SHADOWS, 0, 150, UI_MENU_CLOUD_SHADOWS_DESC, 5, "%.0f %%");
    opt_slider("TOTK_SCENERY_CLOUD_DENSITY", UI_MENU_SCENERY_CLOUD_DENSITY, 25, 400, UI_MENU_SCENERY_CLOUD_DENSITY_DESC, 5,
               "%.0f %%");
    opt_slider("TOTK_SCENERY_CLOUD_OPACITY", UI_MENU_SCENERY_CLOUD_OPACITY, 0, 350, UI_MENU_SCENERY_CLOUD_OPACITY_DESC, 5,
               "%.0f %%");
    opt_slider("TOTK_SCENERY_CLOUD_SIZE", UI_MENU_SCENERY_CLOUD_SIZE, 25, 400, UI_MENU_SCENERY_CLOUD_SIZE_DESC, 5,
               "%.0f %%");
    opt_slider("TOTK_SCENERY_CLOUD_SPEED", UI_MENU_SCENERY_CLOUD_SPEED, 0, 400, UI_MENU_SCENERY_CLOUD_SPEED_DESC, 5,
               "%.0f %%");
    opt_toggle("TOTK_SCENERY_CLOUD_HIGH", UI_MENU_SCENERY_CLOUD_HIGH, UI_MENU_SCENERY_CLOUD_HIGH_DESC);
    opt_toggle("TOTK_SCENERY_SKY_BIOMES", UI_MENU_SCENERY_SKY_BIOMES, UI_MENU_SCENERY_SKY_BIOMES_DESC);

    // Ray tracing: one row of levels over the rows that make them up. The group is left out on a GPU without ray
    // queries (the Steam Deck among them), where none of it can run.
    if (vk_hwrt_supported()) {
        opt_group(UI_MENU_GRP_HWRT);
        // rt_preset is the menu's own record: the game reads the settings below it. Picking a level writes them
        // (vk_hwrt.c vk_hwrt_preset_apply), and after the rows the record is set to the level they add up to, so a
        // row moved here or a totk.ini written by hand shows as what it is. Custom is offered only while it holds.
        const char *lvl_v[] = {"off", "low", "medium", "high", "custom"};
        const char *lvl_n[] = {menu_text(UI_MENU_HWRT_OFF), menu_text(UI_MENU_GTAO_LOW), menu_text(UI_MENU_GTAO_MED),
                               menu_text(UI_MENU_GTAO_HIGH), menu_text(UI_MENU_COLOR_CUSTOM)};
        const bool rt_on = strcmp(cfg_value("TOTK_HWRT"), "off") != 0;
        // Ray tracing is set up when the game starts: turned on from off it waits for a restart, and the row says so
        const char *rt_wait = rt_on && !vk_hwrt_xfb_enabled() ? menu_text(UI_MENU_RESTART_NEEDED) : nullptr;
        if (opt_choice_list("TOTK_RT_PRESET", UI_MENU_HWRT, lvl_v, lvl_n,
                            strcmp(cfg_value("TOTK_RT_PRESET"), "custom") ? 4 : 5, UI_MENU_RT_PRESET_DESC, -1, rt_wait)) {
            vk_hwrt_preset_apply(cfg_value("TOTK_RT_PRESET"));
            cfg_save();
        }
        if (strcmp(cfg_value("TOTK_HWRT"), "off")) {
            static const UiTextId hwrt_m[] = {UI_MENU_HWRT_OFF, UI_MENU_HWRT_RTAO, UI_MENU_HWRT_SHADOWS, UI_MENU_HWRT_BOTH};
            opt_choice("TOTK_HWRT", UI_MENU_RT_PARTS, hwrt_m, 4, UI_MENU_HWRT_DESC);
            opt_slider("TOTK_HWRT_STRENGTH", UI_MENU_HWRT_STR, 0, 150, UI_MENU_HWRT_STR_DESC, 5, "%.0f %%");
            if (strcmp(cfg_value("TOTK_HWRT"), "rtao"))
                opt_slider("TOTK_HWRT_SOFTNESS", UI_MENU_HWRT_SOFT, 0, 100, UI_MENU_HWRT_SOFT_DESC, 5, "%.0f %%");
            if (strcmp(cfg_value("TOTK_HWRT"), "rtao"))
                opt_slider("TOTK_HWRT_SHADOW_DIST", UI_MENU_HWRT_DIST, 20, 150, UI_MENU_HWRT_DIST_DESC, 5, "%.0f m");
            opt_slider("TOTK_HWRT_SKY", UI_MENU_RT_SKY, 0, 100, UI_MENU_RT_SKY_DESC, 5, "%.0f %%");
            opt_slider("TOTK_RTGI", UI_MENU_RT_GI, 0, 300, UI_MENU_RT_GI_DESC, 10, "%.0f %%");
            opt_toggle("TOTK_HWRT_CHARS", UI_MENU_RT_CHARS, UI_MENU_RT_CHARS_DESC);
            opt_toggle("TOTK_HWRT_LIGHTS", UI_MENU_RT_LIGHTS, UI_MENU_RT_LIGHTS_DESC);
            opt_toggle("TOTK_RT_STATIC_CACHE", UI_MENU_RT_CACHE, UI_MENU_RT_CACHE_DESC);
        }
        const char *lvl = vk_hwrt_preset_current();
        if (strcmp(cfg_value("TOTK_RT_PRESET"), lvl)) cfg_set("TOTK_RT_PRESET", lvl);
    }

    opt_group(UI_MENU_GRP_STYLE);
    opt_toggle("TOTK_CEL_SHADING", UI_MENU_CEL_SHADING, UI_MENU_CEL_SHADING_DESC);
    // Cel shading itself changes at once, but a mod patch made for cel shading off (ZGW's Zelda) is taken in or out
    // only at start (mods_patches.c): say so under the row, or the player sees the old skin and thinks it missing.
    if (mods_cel_patch_waiting()) opt_text(UI_MENU_CEL_SHADING_PATCH_RESTART, true);
    opt_slider("TOTK_EYE_LIGHT", UI_MENU_EYE_LIGHT, 0, 200, UI_MENU_EYE_LIGHT_DESC, 10, "%.0f %%");

    opt_end();
}

// Debounced save for materials.ini so dragging or holding a slider updates the GPU LUT every frame without stalling
// on disk writes; flushed after 400 ms idle or immediately when the menu closes.
static uint64_t g_matl_save_at;
static int matl_save_tick(int force) {
    if (!g_matl_save_at) return 0;
    if (!force && plat_now_ns() < g_matl_save_at) return 1;
    g_matl_save_at = 0;
    vk_matlayer_profile_save();
    return 0;
}

static bool matl_profile_differs(const VkMatlProfile &a, const VkMatlProfile &b) {
    return fabsf(a.rough - b.rough) > 1e-4f || fabsf(a.metallic - b.metallic) > 1e-4f ||
           fabsf(a.f0 - b.f0) > 1e-4f || fabsf(a.coat - b.coat) > 1e-4f ||
           fabsf(a.coat_rough - b.coat_rough) > 1e-4f || fabsf(a.sheen - b.sheen) > 1e-4f ||
           fabsf(a.sheen_pow - b.sheen_pow) > 1e-4f || fabsf(a.sheen_tint - b.sheen_tint) > 1e-4f ||
           fabsf(a.diff_mul - b.diff_mul) > 1e-4f || fabsf(a.emissive - b.emissive) > 1e-4f ||
           fabsf(a.ssr - b.ssr) > 1e-4f || fabsf(a.sss_boost - b.sss_boost) > 1e-4f;
}

// The name of a material kind in the menu's language.
static const char *matl_kind_text(int kind) {
    switch (kind) {
    case VK_MATL_KIND_CLOTH: return menu_text(UI_MENU_MATL_KIND_CLOTH);
    case VK_MATL_KIND_LEATHER: return menu_text(UI_MENU_MATL_KIND_LEATHER);
    case VK_MATL_KIND_SILK: return menu_text(UI_MENU_MATL_KIND_SILK);
    case VK_MATL_KIND_METAL: return menu_text(UI_MENU_MATL_KIND_METAL);
    case VK_MATL_KIND_FUR: return menu_text(UI_MENU_MATL_KIND_FUR);
    case VK_MATL_KIND_SKIN: return menu_text(UI_MENU_MATL_KIND_SKIN);
    case VK_MATL_KIND_THIN_SKIN: return menu_text(UI_MENU_MATL_KIND_THIN_SKIN);
    case VK_MATL_KIND_RUBBER: return menu_text(UI_MENU_MATL_KIND_RUBBER);
    case VK_MATL_KIND_LATEX: return menu_text(UI_MENU_MATL_KIND_LATEX);
    case VK_MATL_KIND_PLASTIC: return menu_text(UI_MENU_MATL_KIND_PLASTIC);
    case VK_MATL_KIND_GEM: return menu_text(UI_MENU_MATL_KIND_GEM);
    case VK_MATL_KIND_GLASS: return menu_text(UI_MENU_MATL_KIND_GLASS);
    case VK_MATL_KIND_SCALES: return menu_text(UI_MENU_MATL_KIND_SCALES);
    case VK_MATL_KIND_WET: return menu_text(UI_MENU_MATL_KIND_WET);
    case VK_MATL_KIND_STONE: return menu_text(UI_MENU_MATL_KIND_STONE);
    case VK_MATL_KIND_BONE: return menu_text(UI_MENU_MATL_KIND_BONE);
    case VK_MATL_KIND_EMISSIVE: return menu_text(UI_MENU_MATL_KIND_EMISSIVE);
    case VK_MATL_KIND_HAIR: return menu_text(UI_MENU_MATL_KIND_HAIR);
    default: return "";
    }
}

// The Materials page's gloss per type of item (vk_itemtype.h), in percent, saved with the materials.
static void matl_item_rows(void) {
    static const struct { int type; UiTextId name, desc; } R[] = {
        {VK_ITEM_ARMOR, UI_MENU_MATL_TYPE_ARMOR, UI_MENU_MATL_TYPE_ARMOR_DESC},
        {VK_ITEM_WEAPON, UI_MENU_MATL_TYPE_WEAPON, UI_MENU_MATL_TYPE_WEAPON_DESC},
        {VK_ITEM_ENEMY, UI_MENU_MATL_TYPE_ENEMY, UI_MENU_MATL_TYPE_ENEMY_DESC},
        {VK_ITEM_PEOPLE, UI_MENU_MATL_TYPE_PEOPLE, UI_MENU_MATL_TYPE_PEOPLE_DESC},
        {VK_ITEM_ITEM, UI_MENU_MATL_TYPE_ITEM, UI_MENU_MATL_TYPE_ITEM_DESC},
        {VK_ITEM_STONE, UI_MENU_MATL_TYPE_STONE, UI_MENU_MATL_TYPE_STONE_DESC},
        {VK_ITEM_TERRAIN, UI_MENU_MATL_TYPE_TERRAIN, UI_MENU_MATL_TYPE_TERRAIN_DESC},
        {VK_ITEM_WOOD, UI_MENU_MATL_TYPE_WOOD, UI_MENU_MATL_TYPE_WOOD_DESC},
        {VK_ITEM_METAL, UI_MENU_MATL_TYPE_METAL, UI_MENU_MATL_TYPE_METAL_DESC},
        {VK_ITEM_CLOTH, UI_MENU_MATL_TYPE_CLOTH, UI_MENU_MATL_TYPE_CLOTH_DESC},
        {VK_ITEM_PLANT, UI_MENU_MATL_TYPE_PLANT, UI_MENU_MATL_TYPE_PLANT_DESC},
        {VK_ITEM_OBJECT, UI_MENU_MATL_TYPE_OBJECT, UI_MENU_MATL_TYPE_OBJECT_DESC},
    };
    opt_group_text(menu_text(UI_MENU_MATL_GRP_TYPES));
    opt_text_str(menu_text(UI_MENU_MATL_TYPES_NOTE));
    bool any = false;
    for (const auto &r : R) {
        float v = roundf(vk_itemtype_gloss(r.type) * 100.0f);
        char id[32];
        snprintf(id, sizeof id, "##matl_type_%s", vk_itemtype_key(r.type));
        if (opt_slider_text(id, menu_text(r.name), &v, 0.0f, -100.0f, 100.0f, menu_text(r.desc), 5.0f, "%.0f %%")) {
            vk_matlayer_type_set(r.type, v / 100.0f);
            g_matl_save_at = plat_now_ns() + 400000000ull;
        }
        any |= v != 0.0f;
    }
    if (any && !strcmp(cfg_stored("TOTK_SSR_QUALITY"), "off"))
        opt_text_str(menu_text(UI_MENU_MATL_TYPES_NO_SSR), true);
    if (opt_text_row("##matl_type_reset", menu_text(UI_MENU_MATL_TYPES_RESET),
                     menu_text(any ? UI_MENU_MATL_RESET : UI_MENU_MATL_AT_DEFAULT), nullptr,
                     menu_text(UI_MENU_MATL_TYPES_RESET_DESC), false) == 2) {
        for (const auto &r : R) vk_matlayer_type_set(r.type, 0.0f);
        vk_matlayer_profile_save();
        g_matl_save_at = 0;
    }
}

// The Materials page's list of the surfaces picked with the gloss key (vk_itempick.h).
static void matl_pick_rows(void) {
    static VkItemPick list[VK_PICKS_MAX];
    int n = vk_itempick_list(list, VK_PICKS_MAX);
    opt_group_text(menu_text(UI_MENU_GLOSS_PICK_GRP));
    opt_text_str(menu_text(UI_MENU_GLOSS_PICK_NOTE));
    if (!n) return opt_text_str(menu_text(UI_MENU_GLOSS_PICK_EMPTY));
    const char *levels[VK_PICK_LEVELS] = {menu_text(UI_MENU_GLOSS_PICK_REMOVE), menu_text(UI_MENU_GLOSS_PICK_SATIN),
                                          menu_text(UI_MENU_GLOSS_PICK_POLISHED), menu_text(UI_MENU_GLOSS_PICK_WET)};
    for (int i = 0; i < n; i++) {
        char id[40], unnamed[32];
        snprintf(id, sizeof id, "##matl_pick_%016llx", (unsigned long long)list[i].id);
        snprintf(unnamed, sizeof unnamed, "%016llx", (unsigned long long)list[i].id);
        int level = list[i].level;
        if (opt_pick_text(id, list[i].name[0] ? list[i].name : unnamed, levels, VK_PICK_LEVELS, &level,
                          menu_text(UI_MENU_GLOSS_PICK_ROW_DESC), nullptr))
            vk_itempick_set(list[i].id, level);
    }
    if (!strcmp(cfg_stored("TOTK_SSR_QUALITY"), "off")) opt_text_str(menu_text(UI_MENU_MATL_TYPES_NO_SSR), true);
    if (opt_text_row("##matl_pick_clear", menu_text(UI_MENU_GLOSS_PICK_CLEAR), menu_text(UI_MENU_GLOSS_PICK_REMOVE), nullptr,
                     menu_text(UI_MENU_GLOSS_PICK_CLEAR_DESC), false) == 2)
        vk_itempick_clear();
}

// Materials: live per-material PBR response tuning backed by the 32x4 RGBA32F LUT in vk_matlayer.c and saved to
// materials.ini beside totk.ini. Covers all 17 outfit/skin material kinds plus Hair.
static void tab_materials(float scale) {
    opt_begin("##materials", scale);

    if (cfg_stored_bool("TOTK_CEL_SHADING"))
        opt_text_str(menu_text(UI_MENU_MATL_CEL_WARNING), true);

    opt_group_text(menu_text(UI_MENU_MATL_GRP_PREVIEW));
    bool dbg = vk_matlayer_debug_get() != 0;
    if (opt_toggle_text("##matl_debug", menu_text(UI_MENU_MATL_DEBUG),
                        menu_text(UI_MENU_MATL_DEBUG_DESC), dbg)) {
        vk_matlayer_debug_set(!dbg);
    }

    matl_item_rows();
    matl_pick_rows();

    opt_group_text(menu_text(UI_MENU_MATL_GRP_MATERIAL));
    static int cur_idx = 0;   // 0..17 -> kind 1..18 (Cloth..Hair)
    const int n_kinds = VK_MATL_KIND_COUNT - 1;
    const char *kind_names[VK_MATL_KIND_COUNT];
    for (int i = 0; i < n_kinds; i++) kind_names[i] = matl_kind_text(i + 1);
    int kind = cur_idx + 1;
    VkMatlProfile p = vk_matlayer_profile_get(kind);
    VkMatlProfile d = vk_matlayer_profile_default(kind);
    bool mod = matl_profile_differs(p, d);
    opt_pick_text("##matl_kind", menu_text(UI_MENU_MATL_KIND), kind_names, n_kinds, &cur_idx,
                  menu_text(UI_MENU_MATL_KIND_DESC), mod ? menu_text(UI_MENU_MATL_MODIFIED) : nullptr);
    kind = cur_idx + 1;
    p = vk_matlayer_profile_get(kind);
    d = vk_matlayer_profile_default(kind);
    mod = matl_profile_differs(p, d);

    char grp[256];
    snprintf(grp, sizeof grp, menu_text(UI_MENU_MATL_PROPERTIES), matl_kind_text(kind));
    opt_group_text(grp);

    bool changed = false;
    if (kind == VK_MATL_KIND_HAIR) {
        changed |= opt_slider_text("##matl_rough", menu_text(UI_MENU_MATL_ROUGH), &p.rough, d.rough, 0.10f, 1.00f,
                                   menu_text(UI_MENU_MATL_HAIR_ROUGH_DESC), 0.02f, "%.2f");
        changed |= opt_slider_text("##matl_coat", menu_text(UI_MENU_MATL_HAIR_STRAND), &p.coat, d.coat, 0.00f,
                                   0.60f, menu_text(UI_MENU_MATL_HAIR_STRAND_DESC), 0.01f, "%.2f");
        changed |= opt_slider_text("##matl_coat_rough", menu_text(UI_MENU_MATL_HAIR_WHITE), &p.coat_rough,
                                   d.coat_rough, 0.000f, 0.200f, menu_text(UI_MENU_MATL_HAIR_WHITE_DESC), 0.005f,
                                   "%.3f");
        changed |= opt_slider_text("##matl_sheen", menu_text(UI_MENU_MATL_SHEEN), &p.sheen, d.sheen, 0.00f, 0.50f,
                                   menu_text(UI_MENU_MATL_HAIR_SHEEN_DESC), 0.01f, "%.2f");
        changed |= opt_slider_text("##matl_sss", menu_text(UI_MENU_MATL_HAIR_BACKLIT), &p.sss_boost, d.sss_boost,
                                   0.00f, 1.50f, menu_text(UI_MENU_MATL_HAIR_BACKLIT_DESC), 0.05f, "%.2f");
        changed |= opt_slider_text("##matl_diff", menu_text(UI_MENU_MATL_DIFFUSE), &p.diff_mul, d.diff_mul, 0.50f,
                                   1.50f, menu_text(UI_MENU_MATL_HAIR_DIFFUSE_DESC), 0.02f, "%.2f");
        changed |= opt_slider_text("##matl_emissive", menu_text(UI_MENU_MATL_GLOW), &p.emissive, d.emissive, 0.00f,
                                   2.00f, menu_text(UI_MENU_MATL_HAIR_GLOW_DESC), 0.05f, "%.2f");
    } else {
        changed |= opt_slider_text("##matl_rough", menu_text(UI_MENU_MATL_ROUGH), &p.rough, d.rough, 0.02f, 1.00f,
                                   menu_text(UI_MENU_MATL_ROUGH_DESC), 0.02f, "%.2f");
        changed |= opt_slider_text("##matl_metal", menu_text(UI_MENU_MATL_METALLIC), &p.metallic, d.metallic,
                                   0.00f, 1.00f, menu_text(UI_MENU_MATL_METALLIC_DESC), 0.05f, "%.2f");
        changed |= opt_slider_text("##matl_f0", menu_text(UI_MENU_MATL_F0), &p.f0, d.f0, 0.010f, 0.250f,
                                   menu_text(UI_MENU_MATL_F0_DESC), 0.005f, "%.3f");
        changed |= opt_slider_text("##matl_coat", menu_text(UI_MENU_MATL_COAT), &p.coat, d.coat, 0.00f, 1.00f,
                                   menu_text(UI_MENU_MATL_COAT_DESC), 0.05f, "%.2f");
        if (p.coat > 0.0f || d.coat > 0.0f) {
            changed |= opt_slider_text("##matl_coat_rough", menu_text(UI_MENU_MATL_COAT_ROUGH), &p.coat_rough,
                                       d.coat_rough, 0.02f, 0.60f, menu_text(UI_MENU_MATL_COAT_ROUGH_DESC), 0.02f,
                                       "%.2f");
        }
        changed |= opt_slider_text("##matl_sheen", menu_text(UI_MENU_MATL_SHEEN), &p.sheen, d.sheen, 0.00f, 1.00f,
                                   menu_text(UI_MENU_MATL_SHEEN_DESC), 0.02f, "%.2f");
        if (p.sheen > 0.0f || d.sheen > 0.0f) {
            changed |= opt_slider_text("##matl_sheen_pow", menu_text(UI_MENU_MATL_SHEEN_POW), &p.sheen_pow,
                                       d.sheen_pow, 1.0f, 8.0f, menu_text(UI_MENU_MATL_SHEEN_POW_DESC), 0.5f,
                                       "%.1f");
            changed |= opt_slider_text("##matl_sheen_tint", menu_text(UI_MENU_MATL_SHEEN_TINT), &p.sheen_tint,
                                       d.sheen_tint, 0.00f, 1.00f, menu_text(UI_MENU_MATL_SHEEN_TINT_DESC), 0.05f,
                                       "%.2f");
        }
        changed |= opt_slider_text("##matl_diff", menu_text(UI_MENU_MATL_DIFFUSE), &p.diff_mul, d.diff_mul, 0.40f,
                                   1.50f, menu_text(UI_MENU_MATL_DIFFUSE_DESC), 0.02f, "%.2f");
        changed |= opt_slider_text("##matl_ssr", menu_text(UI_MENU_MATL_SSR), &p.ssr, d.ssr, 0.00f, 1.00f,
                                   menu_text(UI_MENU_MATL_SSR_DESC), 0.05f, "%.2f");
        changed |= opt_slider_text("##matl_emissive", menu_text(UI_MENU_MATL_GLOW), &p.emissive, d.emissive, 0.00f,
                                   2.00f, menu_text(UI_MENU_MATL_GLOW_DESC), 0.05f, "%.2f");
        if (kind == VK_MATL_KIND_SKIN || kind == VK_MATL_KIND_THIN_SKIN) {
            changed |= opt_slider_text("##matl_sss", menu_text(UI_MENU_MATL_SCATTER), &p.sss_boost, d.sss_boost,
                                       0.00f, 2.50f,
                                       menu_text(kind == VK_MATL_KIND_THIN_SKIN ? UI_MENU_MATL_SCATTER_THIN_DESC
                                                                         : UI_MENU_MATL_SCATTER_DESC),
                                       0.05f, "%.2f");
        } else {
            changed |= opt_slider_text("##matl_sss", menu_text(UI_MENU_MATL_WRAP), &p.sss_boost, d.sss_boost,
                                       0.00f, 1.00f, menu_text(UI_MENU_MATL_WRAP_DESC), 0.02f, "%.2f");
        }
    }

    if (changed) {
        vk_matlayer_profile_set(kind, &p);
        g_matl_save_at = plat_now_ns() + 400000000ull;
    }

    opt_group_text(menu_text(UI_MENU_MATL_GRP_RESET));
    char reset_lbl[256];
    snprintf(reset_lbl, sizeof reset_lbl, menu_text(UI_MENU_MATL_RESET_ONE), matl_kind_text(kind));
    if (opt_text_row("##matl_reset_one", reset_lbl,
                     menu_text(mod ? UI_MENU_MATL_RESET : UI_MENU_MATL_AT_DEFAULT), nullptr,
                     menu_text(UI_MENU_MATL_RESET_ONE_DESC), false) == 2) {
        vk_matlayer_profile_reset(kind);
        g_matl_save_at = 0;
    }
    if (opt_text_row("##matl_reset_all", menu_text(UI_MENU_MATL_RESET_ALL),
                     menu_text(UI_MENU_MATL_RESET_ALL_VALUE), nullptr,
                     menu_text(UI_MENU_MATL_RESET_ALL_DESC), false) == 2) {
        vk_matlayer_profile_reset(-1);
        g_matl_save_at = 0;
    }
    opt_text_str(menu_text(UI_MENU_MATL_SAVED_NOTE));

    opt_end();
}

// Image quality: what the 3D scene is rendered at and with, then the edge solving switches and the supersampling
// filter, with what each costs, then textures and distance. MSAA is the one that
// costs real frames, so it says so on the row itself rather than only in its description.
static void tab_image(float scale) {
    opt_begin("##aa", scale);
    rows_upscaling();

    opt_group(UI_MENU_GRP_AA);
    opt_text_row("##aa_cost", menu_text(UI_MENU_AA_COST), menu_text(UI_MENU_AA_COST_VALUE), "RTX 4090, 3840 × 2160",
                 menu_text(UI_MENU_AA_COST_DESC), false);
    opt_toggle("TOTK_FXAA", UI_MENU_FXAA, UI_MENU_FXAA_DESC);
    static const UiTextId smaa_q[] = {UI_MENU_GTAO_OFF, UI_MENU_GTAO_LOW, UI_MENU_GTAO_MED, UI_MENU_GTAO_HIGH, UI_MENU_GTAO_ULTRA};
    opt_choice("TOTK_SMAA", UI_MENU_SMAA, smaa_q, 5, UI_MENU_SMAA_DESC);
    opt_slider("TOTK_SCENE_SHARPEN", UI_MENU_SCENE_SHARPEN, 0, 100, UI_MENU_SCENE_SHARPEN_DESC, 5, "%.0f %%");
    if (vk_msaa_upscaler_blocked()) {
        ImGui::BeginDisabled();
        static const UiTextId msaa_off[] = {UI_MENU_GTAO_OFF};
        opt_choice("TOTK_MSAA", UI_MENU_MSAA, msaa_off, 1, UI_MENU_MSAA_BLOCKED);
        ImGui::EndDisabled();
    } else if (vk_msaa_max_samples() >= 2) {
        static const UiTextId msaa_q[] = {UI_MENU_GTAO_OFF, UI_MENU_MSAA_2X, UI_MENU_MSAA_4X, UI_MENU_MSAA_8X};
        int n_msaa = vk_msaa_max_samples() >= 8 ? 4 : vk_msaa_max_samples() >= 4 ? 3 : 2;
        opt_choice("TOTK_MSAA", UI_MENU_MSAA, msaa_q, n_msaa, UI_MENU_MSAA_DESC);
        if (strcmp(cfg_value("TOTK_MSAA"), "off")) {
            static const UiTextId msaa_sh[] = {UI_MENU_MSAA_STD, UI_MENU_MSAA_SS};
            opt_choice("TOTK_MSAA_SHADING", UI_MENU_MSAA_SHADING, msaa_sh, 2, UI_MENU_MSAA_SHADING_DESC);
        }
    }

    opt_group(UI_MENU_GRP_SUPERSAMPLING);
    static const UiTextId down[] = {UI_MENU_DOWN_BILINEAR, UI_MENU_DOWN_CATMULL, UI_MENU_DOWN_LANCZOS};
    opt_choice("TOTK_DOWNSCALER", UI_MENU_DOWNSCALER, down, 3, UI_MENU_DOWNSCALER_DESC);

    rows_textures();
    opt_end();
}

// The first name pattern (with one %02d) makes from 1 to 99 that none of the n listed files has, so a save never
// replaces a file an earlier session saved (the list is the folder's files, name_size bytes apart from names); "" when
// all 99 are taken.
static void next_free_name(const char *pattern, const char *names, size_t name_size, int n, char *out, size_t cap) {
    for (int k = 1; k <= 99; k++) {
        snprintf(out, cap, pattern, k);
        int i = 0;
        while (i < n && strcasecmp(names + i * name_size, out)) i++;
        if (i == n) return;
    }
    out[0] = 0;
}

#include "ui/look_tab.inc"
#include "ui/shader_tab.inc"

static void tab_color(float scale) {
    opt_begin("##color", scale);
    bool hdr = vk_hdr_wanted() != 0;
    bool hdr_live = vk_hdr_active() != 0;
    bool tm_ok = vk_color_tonemap_matched() != 0;

    // HDR output first: the switch and the brightness it needs, then the status rows and the grading
    opt_group(UI_MENU_GRP_HDR);
    opt_toggle("TOTK_HDR", UI_MENU_HDR, UI_MENU_HDR_DESC);
    if (hdr || hdr_live) {   // the nits only act on an HDR picture
        opt_slider("TOTK_HDR_PEAK_NITS", UI_MENU_HDR_PEAK, 400, 10000, UI_MENU_HDR_PEAK_DESC, 50, "%.0f");
        opt_slider("TOTK_HDR_GAME_NITS", UI_MENU_HDR_GAME, 80, 500, UI_MENU_HDR_GAME_DESC, 5, "%.0f");
        opt_slider("TOTK_HDR_UI_NITS", UI_MENU_HDR_UI, 80, 500, UI_MENU_HDR_UI_DESC, 5, "%.0f");
        opt_slider("TOTK_HDR_HUE", UI_MENU_HDR_HUE, 0, 100, UI_MENU_HDR_HUE_DESC, 5, "%.0f %%");
    }

    // 8.1 Header / Status
    opt_group(UI_MENU_GRP_CG_STATUS);
    const char *grade_st = menu_text(!tm_ok                           ? UI_MENU_CG_ST_WAITING
                                     : hdr || vk_color_alias_ready() ? UI_MENU_CG_ST_ON
                                                                     : UI_MENU_CG_ST_NEXT);
    const char *out_st = hdr_live ? "10-bit HDR10 (PQ)"
                       : vk_color_sdr10_active() ? "10-bit SDR (A2B10G10R10)"
                                                 : "8-bit SDR";
    opt_text_row("##cg_st_grade", menu_text(UI_MENU_CG_ST_GRADE), grade_st, menu_text(UI_MENU_CG_ST_HUD),
                 menu_text(UI_MENU_CG_ST_GRADE_DESC), false);
    opt_text_row("##cg_st_out", menu_text(UI_MENU_CG_ST_OUT), hdr ? "HDR" : "SDR", out_st,
                 menu_text(UI_MENU_CG_ST_OUT_DESC), false);
    opt_toggle("TOTK_COLOR_BYPASS", UI_MENU_CG_BYPASS, UI_MENU_CG_BYPASS_DESC);
    if (opt_button("##cg_reset", UI_MENU_CG_RESET, UI_MENU_CG_RESET_DESC)) {
        vk_color_reset_defaults(hdr ? 1 : 0);
        opt_save_soon();
    }

    // 8.8 Presets: one list of the built-in ones and the files of color-presets/ (a file is stored under its name with
    // .ini, so it never reads as a built-in one). Custom keeps the sliders as they are.
    opt_group(UI_MENU_GRP_CG_PRESETS);
    enum { MAX_PRESETS = 64, MAX_BUILTIN = 8 };
    static char preset_files[MAX_PRESETS][128];
    static int preset_count = -1;
    static double preset_read;
    if (preset_count < 0 || ImGui::GetTime() - preset_read > 2.0) {   // a file put in the folder shows without a restart
        preset_count = vk_color_preset_list(preset_files, MAX_PRESETS);
        preset_read = ImGui::GetTime();
    }
    const char *pvals[MAX_BUILTIN + MAX_PRESETS], *pnames[MAX_BUILTIN + MAX_PRESETS];
    char shown[MAX_PRESETS][128];
    int pn = 0;
    auto builtin = [&](const char *value, UiTextId name) { pvals[pn] = value, pnames[pn++] = menu_text(name); };
    builtin("default", UI_MENU_CG_PRESET_DEFAULT);
    builtin("neutral", UI_MENU_CG_PRESET_NEUTRAL);
    builtin("punchy", UI_MENU_CG_PRESET_PUNCHY);
    builtin("filmic", UI_MENU_CG_PRESET_FILMIC);
    if (!hdr) {   // these two have no HDR values
        builtin("lulu", UI_MENU_CG_PRESET_LULU);
        builtin("daydream", UI_MENU_CG_PRESET_DAYDREAM);
    }
    for (int i = 0; i < preset_count; i++) {
        snprintf(shown[i], sizeof shown[i], "%s", preset_files[i]);
        if (char *ext = strrchr(shown[i], '.')) *ext = 0;
        for (char *c = shown[i]; *c; c++)
            if (*c == '_') *c = ' ';
        pvals[pn] = preset_files[i], pnames[pn++] = shown[i];
    }
    builtin("custom", UI_MENU_CG_PRESET_CUSTOM);
    if (opt_choice_list("TOTK_COLOR_PRESET", UI_MENU_COLOR_PRESET, pvals, pnames, pn, UI_MENU_COLOR_PRESET_DESC)) {
        char pv[128];   // a copy: loading writes the setting
        snprintf(pv, sizeof pv, "%s", cfg_stored("TOTK_COLOR_PRESET"));
        bool file = false;
        for (int i = 0; i < preset_count; i++) file |= !strcmp(pv, preset_files[i]);
        if (file) vk_color_preset_load(pv);
        else if (strcmp(pv, "custom") != 0) vk_color_apply_builtin_preset(pv, hdr ? 1 : 0);
        opt_save_soon();
    }
    char save_name[64];
    next_free_name("user_%02d.ini", preset_files[0], sizeof preset_files[0], preset_count, save_name, sizeof save_name);
    if (save_name[0] &&
        opt_button("##cg_save_preset", UI_MENU_CG_SAVE_PRESET, UI_MENU_CG_SAVE_PRESET_DESC, save_name) &&
        vk_color_preset_save(save_name)) {
        preset_count = -1;
        cfg_set("TOTK_COLOR_PRESET", save_name);   // the list shows the file just saved
        opt_save_soon();
    }
    if (opt_button("##cg_copy_hdr", UI_MENU_CG_COPY_HDR, UI_MENU_CG_COPY_HDR_DESC)) {
        vk_color_copy_sdr_to_hdr();
        opt_save_soon();
    }

    bool any_changed = false;

    // 8.2 Tonemap (SDR only)
    opt_group(UI_MENU_GRP_CG_TONEMAP);
    if (!hdr) {
        static const UiTextId curves[] = {UI_MENU_CG_CURVE_GAME, UI_MENU_CG_CURVE_FILMIC, UI_MENU_CG_CURVE_AGX};
        any_changed |= opt_choice("TOTK_COLOR_CURVE", UI_MENU_CG_CURVE, curves, 3, UI_MENU_CG_CURVE_DESC);
        any_changed |= opt_toggle("TOTK_COLOR_GAME_GRADE", UI_MENU_CG_GAME_GRADE, UI_MENU_CG_GAME_GRADE_DESC);
        any_changed |= opt_slider("TOTK_COLOR_SDR_EXPOSURE", UI_MENU_CG_EXPOSURE, -2.0f, 2.0f, UI_MENU_CG_EXPOSURE_DESC, 0.05f, "%+.2f EV");
        any_changed |= opt_slider("TOTK_COLOR_SDR_SCENE_TEMP", UI_MENU_CG_SCENE_TEMP, -50, 50, UI_MENU_CG_SCENE_TEMP_DESC, 1, "%+.0f");
        any_changed |= opt_slider("TOTK_COLOR_SDR_SCENE_TINT", UI_MENU_CG_SCENE_TINT, -50, 50, UI_MENU_CG_SCENE_TINT_DESC, 1, "%+.0f");
    } else {
        opt_text(UI_MENU_CG_HDR_NOTE);
        any_changed |= opt_slider("TOTK_COLOR_HDR_EXPOSURE", UI_MENU_CG_EXPOSURE, -2.0f, 2.0f, UI_MENU_CG_EXPOSURE_DESC, 0.05f, "%+.2f EV");
        any_changed |= opt_slider("TOTK_COLOR_HDR_TEMP", UI_MENU_CG_SCENE_TEMP, -50, 50, UI_MENU_CG_SCENE_TEMP_DESC, 1, "%+.0f");
        any_changed |= opt_slider("TOTK_COLOR_HDR_TINT", UI_MENU_CG_SCENE_TINT, -50, 50, UI_MENU_CG_SCENE_TINT_DESC, 1, "%+.0f");
    }

    // 8.3 Tone
    opt_group(UI_MENU_GRP_CG_TONE);
    if (!hdr) {
        any_changed |= opt_slider("TOTK_COLOR_SDR_BLACK", UI_MENU_CG_BLACK, -10, 20, UI_MENU_CG_BLACK_DESC, 1, "%+.0f %%");
        any_changed |= opt_slider("TOTK_COLOR_SDR_WHITE", UI_MENU_CG_WHITE, 80, 110, UI_MENU_CG_WHITE_DESC, 1, "%.0f %%");
        any_changed |= opt_slider("TOTK_COLOR_SDR_CONTRAST", UI_MENU_COLOR_CONTRAST, 50, 200, UI_MENU_COLOR_CONTRAST_DESC, 2, "%.0f %%");
        any_changed |= opt_slider("TOTK_COLOR_SDR_PIVOT", UI_MENU_CG_PIVOT, 0.30f, 0.70f, UI_MENU_CG_PIVOT_DESC, 0.02f, "%.2f");
        any_changed |= opt_slider("TOTK_COLOR_SDR_SHADOWS", UI_MENU_CG_SHADOWS, -50, 50, UI_MENU_CG_SHADOWS_DESC, 2, "%+.0f");
        any_changed |= opt_slider("TOTK_COLOR_SDR_HIGHLIGHTS", UI_MENU_CG_HIGHLIGHTS, -50, 50, UI_MENU_CG_HIGHLIGHTS_DESC, 2, "%+.0f");
        any_changed |= opt_slider("TOTK_COLOR_SDR_SCURVE", UI_MENU_CG_SCURVE, 0, 100, UI_MENU_CG_SCURVE_DESC, 2, "%.0f %%");
        any_changed |= opt_slider("TOTK_COLOR_SDR_GAMMA", UI_MENU_COLOR_GAMMA, 0.50f, 2.00f, UI_MENU_COLOR_GAMMA_DESC, 0.02f, "%.2f");
        any_changed |= opt_slider("TOTK_COLOR_SDR_BRIGHTNESS", UI_MENU_COLOR_BRIGHTNESS, -30, 30, UI_MENU_COLOR_BRIGHTNESS_DESC, 1, "%+.0f %%");
    } else {
        any_changed |= opt_slider("TOTK_COLOR_HDR_CONTRAST", UI_MENU_COLOR_CONTRAST, 50, 200, UI_MENU_COLOR_CONTRAST_DESC, 2, "%.0f %%");
        any_changed |= opt_slider("TOTK_COLOR_HDR_PIVOT", UI_MENU_CG_PIVOT, 0.30f, 0.70f, UI_MENU_CG_PIVOT_DESC, 0.02f, "%.2f");
        any_changed |= opt_slider("TOTK_COLOR_HDR_GAMMA", UI_MENU_COLOR_GAMMA, 0.50f, 2.00f, UI_MENU_COLOR_GAMMA_DESC, 0.02f, "%.2f");
    }

    // 8.4 Colour
    opt_group(UI_MENU_GRP_CG_COLOR);
    if (!hdr) {
        any_changed |= opt_slider("TOTK_COLOR_SDR_SATURATION", UI_MENU_COLOR_SATURATION, 0, 200, UI_MENU_COLOR_SATURATION_DESC, 2, "%.0f %%");
        any_changed |= opt_slider("TOTK_COLOR_SDR_VIBRANCE", UI_MENU_CG_VIBRANCE, -100, 100, UI_MENU_CG_VIBRANCE_DESC, 2, "%+.0f");
        any_changed |= opt_slider("TOTK_COLOR_SDR_CHROMA", UI_MENU_CG_CHROMA, 0, 200, UI_MENU_CG_CHROMA_DESC, 2, "%.0f %%");
        any_changed |= opt_slider("TOTK_COLOR_SDR_HUE", UI_MENU_CG_HUE, -30, 30, UI_MENU_CG_HUE_DESC, 1, "%+.0f deg");
        any_changed |= opt_slider("TOTK_COLOR_SDR_TEMP", UI_MENU_CG_TEMP, -50, 50, UI_MENU_CG_TEMP_DESC, 1, "%+.0f");
        any_changed |= opt_slider("TOTK_COLOR_SDR_TINT", UI_MENU_CG_TINT, -50, 50, UI_MENU_CG_TINT_DESC, 1, "%+.0f");
        any_changed |= opt_slider("TOTK_COLOR_SDR_GAIN_R", UI_MENU_CG_GAIN_R, 0.80f, 1.20f, UI_MENU_CG_GAIN_DESC, 0.01f, "%.2f");
        any_changed |= opt_slider("TOTK_COLOR_SDR_GAIN_G", UI_MENU_CG_GAIN_G, 0.80f, 1.20f, UI_MENU_CG_GAIN_DESC, 0.01f, "%.2f");
        any_changed |= opt_slider("TOTK_COLOR_SDR_GAIN_B", UI_MENU_CG_GAIN_B, 0.80f, 1.20f, UI_MENU_CG_GAIN_DESC, 0.01f, "%.2f");
        any_changed |= opt_toggle("TOTK_COLOR_SDR_MONO", UI_MENU_CG_MONO, UI_MENU_CG_MONO_DESC);
    } else {
        any_changed |= opt_slider("TOTK_COLOR_HDR_SATURATION", UI_MENU_COLOR_SATURATION, 0, 200, UI_MENU_COLOR_SATURATION_DESC, 2, "%.0f %%");
        any_changed |= opt_slider("TOTK_COLOR_HDR_VIBRANCE", UI_MENU_CG_VIBRANCE, -100, 100, UI_MENU_CG_VIBRANCE_DESC, 2, "%+.0f");
        any_changed |= opt_slider("TOTK_COLOR_HDR_CHROMA", UI_MENU_CG_CHROMA, 0, 200, UI_MENU_CG_CHROMA_DESC, 2, "%.0f %%");
        any_changed |= opt_slider("TOTK_COLOR_HDR_HUE", UI_MENU_CG_HUE, -30, 30, UI_MENU_CG_HUE_DESC, 1, "%+.0f deg");
        any_changed |= opt_slider("TOTK_COLOR_HDR_GAIN_R", UI_MENU_CG_GAIN_R, 0.80f, 1.20f, UI_MENU_CG_GAIN_DESC, 0.01f, "%.2f");
        any_changed |= opt_slider("TOTK_COLOR_HDR_GAIN_G", UI_MENU_CG_GAIN_G, 0.80f, 1.20f, UI_MENU_CG_GAIN_DESC, 0.01f, "%.2f");
        any_changed |= opt_slider("TOTK_COLOR_HDR_GAIN_B", UI_MENU_CG_GAIN_B, 0.80f, 1.20f, UI_MENU_CG_GAIN_DESC, 0.01f, "%.2f");
        any_changed |= opt_toggle("TOTK_COLOR_HDR_MONO", UI_MENU_CG_MONO, UI_MENU_CG_MONO_DESC);
    }

    // Colour ranges (SDR only in v1): hue and saturation of one colour at a time, in OkLab
    opt_group(UI_MENU_GRP_CG_RANGES);
    if (!hdr) {
        any_changed |= opt_slider("TOTK_COLOR_RED_HUE", UI_MENU_CG_RED_HUE, -45, 45, UI_MENU_CG_RANGE_HUE_DESC, 1, "%+.0f deg");
        any_changed |= opt_slider("TOTK_COLOR_RED_SAT", UI_MENU_CG_RED_SAT, 0, 200, UI_MENU_CG_RANGE_SAT_DESC, 5, "%.0f %%");
        any_changed |= opt_slider("TOTK_COLOR_YELLOW_HUE", UI_MENU_CG_YELLOW_HUE, -45, 45, UI_MENU_CG_RANGE_HUE_DESC, 1, "%+.0f deg");
        any_changed |= opt_slider("TOTK_COLOR_YELLOW_SAT", UI_MENU_CG_YELLOW_SAT, 0, 200, UI_MENU_CG_RANGE_SAT_DESC, 5, "%.0f %%");
        any_changed |= opt_slider("TOTK_COLOR_GREEN_HUE", UI_MENU_CG_GREEN_HUE, -45, 45, UI_MENU_CG_RANGE_HUE_DESC, 1, "%+.0f deg");
        any_changed |= opt_slider("TOTK_COLOR_GREEN_SAT", UI_MENU_CG_GREEN_SAT, 0, 200, UI_MENU_CG_RANGE_SAT_DESC, 5, "%.0f %%");
        any_changed |= opt_slider("TOTK_COLOR_CYAN_HUE", UI_MENU_CG_CYAN_HUE, -45, 45, UI_MENU_CG_RANGE_HUE_DESC, 1, "%+.0f deg");
        any_changed |= opt_slider("TOTK_COLOR_CYAN_SAT", UI_MENU_CG_CYAN_SAT, 0, 200, UI_MENU_CG_RANGE_SAT_DESC, 5, "%.0f %%");
        any_changed |= opt_slider("TOTK_COLOR_BLUE_HUE", UI_MENU_CG_BLUE_HUE, -45, 45, UI_MENU_CG_RANGE_HUE_DESC, 1, "%+.0f deg");
        any_changed |= opt_slider("TOTK_COLOR_BLUE_SAT", UI_MENU_CG_BLUE_SAT, 0, 200, UI_MENU_CG_RANGE_SAT_DESC, 5, "%.0f %%");
        any_changed |= opt_slider("TOTK_COLOR_MAGENTA_HUE", UI_MENU_CG_MAGENTA_HUE, -45, 45, UI_MENU_CG_RANGE_HUE_DESC, 1, "%+.0f deg");
        any_changed |= opt_slider("TOTK_COLOR_MAGENTA_SAT", UI_MENU_CG_MAGENTA_SAT, 0, 200, UI_MENU_CG_RANGE_SAT_DESC, 5, "%.0f %%");
    } else {
        opt_text(UI_MENU_CG_RANGES_SDR_ONLY);
    }

    // Split toning and fade (SDR only in v1): one tint for the shadows, one for the highlights
    opt_group(UI_MENU_GRP_CG_SPLIT);
    if (!hdr) {
        any_changed |= opt_slider("TOTK_COLOR_SPLIT_SHADOWS", UI_MENU_CG_SPLIT_SH, 0, 100, UI_MENU_CG_SPLIT_SH_DESC, 5, "%.0f %%");
        any_changed |= opt_slider("TOTK_COLOR_SPLIT_SHADOW_HUE", UI_MENU_CG_SPLIT_SH_HUE, 0, 360, UI_MENU_CG_SPLIT_HUE_DESC, 5, "%.0f deg");
        any_changed |= opt_slider("TOTK_COLOR_SPLIT_HIGHLIGHTS", UI_MENU_CG_SPLIT_HI, 0, 100, UI_MENU_CG_SPLIT_HI_DESC, 5, "%.0f %%");
        any_changed |= opt_slider("TOTK_COLOR_SPLIT_HIGHLIGHT_HUE", UI_MENU_CG_SPLIT_HI_HUE, 0, 360, UI_MENU_CG_SPLIT_HUE_DESC, 5, "%.0f deg");
        any_changed |= opt_slider("TOTK_COLOR_SPLIT_BALANCE", UI_MENU_CG_SPLIT_BAL, -100, 100, UI_MENU_CG_SPLIT_BAL_DESC, 5, "%+.0f");
        any_changed |= opt_slider("TOTK_COLOR_FADE", UI_MENU_CG_FADE, 0, 100, UI_MENU_CG_FADE_DESC, 5, "%.0f %%");
    } else {
        opt_text(UI_MENU_CG_SPLIT_SDR_ONLY);
    }

    // 8.5 3D LUT (SDR only in v1)
    opt_group(UI_MENU_GRP_CG_LUT);
    if (!hdr) {
        static char lut_files[64][128];
        static int lut_count = -1;
        if (lut_count < 0) lut_count = vk_color_lut_list(lut_files, 64);
        const char *vals[65], *names[65];
        vals[0] = "none", names[0] = menu_text(UI_MENU_CG_LUT_NONE);
        for (int i = 0; i < lut_count; i++) vals[i + 1] = lut_files[i], names[i + 1] = lut_files[i];
        any_changed |= opt_choice_list("TOTK_COLOR_LUT", UI_MENU_CG_LUT, vals, names, lut_count + 1, UI_MENU_CG_LUT_DESC);
        any_changed |= opt_slider("TOTK_COLOR_LUT_STRENGTH", UI_MENU_CG_LUT_STRENGTH, 0, 100, UI_MENU_CG_LUT_STRENGTH_DESC, 2, "%.0f %%");
        static const UiTextId interps[] = {UI_MENU_CG_LUT_TETRA, UI_MENU_CG_LUT_TRILIN};
        any_changed |= opt_choice("TOTK_COLOR_LUT_INTERP", UI_MENU_CG_LUT_INTERP, interps, 2, UI_MENU_CG_LUT_INTERP_DESC);
        int lsz = 0; float dmin[3] = {0}, dmax[3] = {1}; char lerr[128] = "";
        char linfo[160];
        if (vk_color_lut_info(&lsz, dmin, dmax, lerr, sizeof lerr))
            snprintf(linfo, sizeof linfo, menu_text(UI_MENU_CG_LUT_INFO_VALUE), lsz, dmin[0], dmax[0]);
        else if (lerr[0])
            snprintf(linfo, sizeof linfo, menu_text(UI_MENU_CG_LUT_ERROR), lerr);
        else
            snprintf(linfo, sizeof linfo, "%s", menu_text(UI_MENU_CG_LUT_NONE_LOADED));
        opt_text_row("##cg_lut_info", menu_text(UI_MENU_CG_LUT_INFO), linfo, nullptr, menu_text(UI_MENU_CG_LUT_INFO_DESC),
                     false);
        if (opt_button("##cg_lut_reload", UI_MENU_CG_LUT_RELOAD, UI_MENU_CG_LUT_RELOAD_DESC)) {
            lut_count = vk_color_lut_list(lut_files, 64);
            vk_color_lut_reload();
        }
    } else {
        opt_text(UI_MENU_CG_LUT_SDR_ONLY);
    }

    // 8.6 Clarity (SDR only in v1)
    opt_group(UI_MENU_GRP_CG_CLARITY);
    if (!hdr) {
        any_changed |= opt_slider("TOTK_COLOR_CLARITY", UI_MENU_CG_CLARITY, 0, 100, UI_MENU_CG_CLARITY_DESC, 2, "%.0f %%");
        any_changed |= opt_slider("TOTK_COLOR_CLARITY_RADIUS", UI_MENU_CG_CLARITY_RAD, 1, 8, UI_MENU_CG_CLARITY_RAD_DESC, 1, "%.0f px");
        any_changed |= opt_slider("TOTK_COLOR_CLARITY_THRESH", UI_MENU_CG_CLARITY_TH, 0, 20, UI_MENU_CG_CLARITY_TH_DESC, 1, "%.0f %%");
        any_changed |= opt_slider("TOTK_COLOR_CLARITY_LIMIT", UI_MENU_CG_CLARITY_LIMIT, 1, 18, UI_MENU_CG_CLARITY_LIMIT_DESC, 0.5f, "%.1f %%");
    } else {
        opt_text(UI_MENU_CG_CLARITY_SDR_ONLY);
    }

    // Automatic colour correction (SDR only in v1): measured each frame on the GPU (scene_auto.comp)
    opt_group(UI_MENU_GRP_CG_AUTO);
    if (!hdr) {
        any_changed |= opt_slider("TOTK_COLOR_AUTO_BLACK", UI_MENU_CG_AUTO_BLACK, 0, 100, UI_MENU_CG_AUTO_BLACK_DESC, 5, "%.0f %%");
        any_changed |= opt_slider("TOTK_COLOR_AUTO_WHITE", UI_MENU_CG_AUTO_WHITE, 0, 100, UI_MENU_CG_AUTO_WHITE_DESC, 5, "%.0f %%");
        any_changed |= opt_slider("TOTK_COLOR_AUTO_MID", UI_MENU_CG_AUTO_MID, 0, 100, UI_MENU_CG_AUTO_MID_DESC, 5, "%.0f %%");
        any_changed |= opt_slider("TOTK_COLOR_AUTO_TIME", UI_MENU_CG_AUTO_TIME, 0.1f, 5, UI_MENU_CG_AUTO_TIME_DESC, 0.1f, "%.1f s");
    } else {
        opt_text(UI_MENU_CG_AUTO_SDR_ONLY);
    }

    // Bloom (SDR only in v1): a quarter-size glow blurred in two passes (scene_bloom_blur.comp), screen-blended
    opt_group(UI_MENU_GRP_CG_BLOOM);
    if (!hdr) {
        any_changed |= opt_slider("TOTK_COLOR_BLOOM", UI_MENU_CG_BLOOM, 0, 100, UI_MENU_CG_BLOOM_DESC, 5, "%.0f %%");
        any_changed |= opt_slider("TOTK_COLOR_BLOOM_THRESHOLD", UI_MENU_CG_BLOOM_TH, 0, 100, UI_MENU_CG_BLOOM_TH_DESC, 1, "%.0f %%");
        any_changed |= opt_slider("TOTK_COLOR_BLOOM_WIDTH", UI_MENU_CG_BLOOM_WIDTH, 5, 60, UI_MENU_CG_BLOOM_WIDTH_DESC, 1, "%.0f px");
    } else {
        opt_text(UI_MENU_CG_BLOOM_SDR_ONLY);
    }

    // Film look (SDR only in v1): vignette, grain and colour fringes in the grade's pass, before the HUD
    opt_group(UI_MENU_GRP_CG_FILM);
    if (!hdr) {
        any_changed |= opt_slider("TOTK_COLOR_VIGNETTE", UI_MENU_CG_VIGNETTE, 0, 100, UI_MENU_CG_VIGNETTE_DESC, 5, "%.0f %%");
        any_changed |= opt_slider("TOTK_COLOR_GRAIN", UI_MENU_CG_GRAIN, 0, 100, UI_MENU_CG_GRAIN_DESC, 5, "%.0f %%");
        any_changed |= opt_slider("TOTK_COLOR_CHROMATIC", UI_MENU_CG_CHROMATIC, 0, 100, UI_MENU_CG_CHROMATIC_DESC, 5, "%.0f %%");
    } else {
        opt_text(UI_MENU_CG_FILM_SDR_ONLY);
    }

    if (any_changed) cfg_set("TOTK_COLOR_PRESET", "custom");

    // 8.7 Output & HDR
    opt_group(UI_MENU_GRP_CG_OUTPUT);
    static const UiTextId depths[] = {UI_MENU_CG_DEPTH_AUTO, UI_MENU_CG_DEPTH_8, UI_MENU_CG_DEPTH_10};
    opt_choice("TOTK_COLOR_OUTPUT_DEPTH", UI_MENU_CG_DEPTH, depths, 3, UI_MENU_CG_DEPTH_DESC);
    static const UiTextId dithers[] = {UI_MENU_CG_DITHER_OFF, UI_MENU_CG_DITHER_ORD, UI_MENU_CG_DITHER_TRI};
    opt_choice("TOTK_COLOR_DITHER", UI_MENU_CG_DITHER, dithers, 3, UI_MENU_CG_DITHER_DESC);
    opt_end();
}

// A button's result shown in its value for a few seconds: 1 done (done_text), -1 failed.
struct ActionNote { uint64_t until; int result; };

static const char *action_value(const ActionNote &a, UiTextId done_text) {
    if (!a.result || plat_now_ns() > a.until) return "";
    return menu_text(a.result > 0 ? done_text : UI_MENU_ACTION_FAILED);
}

static void action_done(ActionNote &a, bool ok) { a = {plat_now_ns() + 3000000000ull, ok ? 1 : -1}; }

// Camera & photo: the game's own camera first (field of view, first person, the inventory camera), then the free
// camera and its photo tools under their own headings, so a row's heading says which camera it moves. The game's field
// of view and the free camera's lens are separate settings.
static void rows_freecam(void);
#include "menu_paths.inc"
#include "menu_freecam.inc"

void rows_poses(void);   // ui/pose_rows.cpp
static void tab_camera(float scale) {
    opt_begin("##camera", scale);

    opt_group(UI_MENU_GRP_GAME_CAMERA);
    opt_slider("TOTK_FOV", UI_MENU_FOV, 70, 140, UI_MENU_FOV_DESC, 5, "%.0f %%");
    opt_toggle("TOTK_VERT_PLUS", UI_MENU_VERT_PLUS, UI_MENU_VERT_PLUS_DESC);
    opt_toggle("TOTK_KEEP_PLAYER_VISIBLE", UI_MENU_KEEP_PLAYER_VISIBLE, UI_MENU_KEEP_PLAYER_VISIBLE_DESC);
    opt_slider("TOTK_CAM_SPEED_X", UI_MENU_CAM_SPEED_X, 0.1f, 3, UI_MENU_CAM_SPEED_X_DESC, 0.05f, "%.2fx");
    opt_slider("TOTK_CAM_SPEED_Y", UI_MENU_CAM_SPEED_Y, 0.1f, 3, UI_MENU_CAM_SPEED_Y_DESC, 0.05f, "%.2fx");

    if (menu_cam_available()) {
        opt_group(UI_MENU_GRP_MENU_CAM);
        opt_toggle("TOTK_MENU_CAM", UI_MENU_MENU_CAM, UI_MENU_MENU_CAM_DESC);
        opt_slider("TOTK_MENU_CAM_SIDE", UI_MENU_MENU_CAM_SIDE, -3, 3, UI_MENU_MENU_CAM_SIDE_DESC, 0.05f, "%.2f m");
        opt_slider("TOTK_MENU_CAM_HEIGHT", UI_MENU_MENU_CAM_HEIGHT, -2, 3, UI_MENU_MENU_CAM_HEIGHT_DESC, 0.05f, "%.2f m");
        opt_slider("TOTK_MENU_CAM_DISTANCE", UI_MENU_MENU_CAM_DISTANCE, -8, 8, UI_MENU_MENU_CAM_DISTANCE_DESC, 0.1f, "%.1f m");
        opt_slider("TOTK_MENU_CAM_FOV", UI_MENU_MENU_CAM_FOV, 10, 100, UI_MENU_MENU_CAM_FOV_DESC, 1, "%.0f deg");
        opt_slider("TOTK_MENU_CAM_BLUR", UI_MENU_MENU_CAM_BLUR, 0, 100, UI_MENU_MENU_CAM_BLUR_DESC, 5, "%.0f %%");
        opt_toggle("TOTK_MENU_CAM_HIDE_HUD", UI_MENU_MENU_CAM_HUD, UI_MENU_MENU_CAM_HUD_DESC);
    }

    if (first_person_available()) {
        opt_group(UI_MENU_GRP_FIRST_PERSON);
        opt_toggle("TOTK_FIRST_PERSON", UI_MENU_FIRST_PERSON, UI_MENU_FIRST_PERSON_DESC);
        opt_slider("TOTK_FIRST_PERSON_FOV", UI_MENU_FIRST_PERSON_FOV, 0, 115, UI_MENU_FIRST_PERSON_FOV_DESC, 1, "%.0f deg");
        opt_slider("TOTK_FIRST_PERSON_HEIGHT", UI_MENU_FIRST_PERSON_HEIGHT, -40, 40, UI_MENU_FIRST_PERSON_HEIGHT_DESC, 1, "%.0f cm");
        opt_slider("TOTK_FIRST_PERSON_FORWARD", UI_MENU_FIRST_PERSON_FORWARD, -25, 40, UI_MENU_FIRST_PERSON_FORWARD_DESC, 1, "%.0f cm");
        opt_toggle("TOTK_FIRST_PERSON_HIDE_PLAYER", UI_MENU_FIRST_PERSON_HIDE, UI_MENU_FIRST_PERSON_HIDE_DESC);
        static const UiTextId fp_views[] = {UI_MENU_FIRST_PERSON_VIEW_CAMERA, UI_MENU_FIRST_PERSON_VIEW_FACING,
                                            UI_MENU_FIRST_PERSON_VIEW_HEAD};
        opt_choice("TOTK_FIRST_PERSON_VIEW", UI_MENU_FIRST_PERSON_VIEW, fp_views, 3, UI_MENU_FIRST_PERSON_VIEW_DESC);
        // The smoothing only acts on the "Link's facing" view.
        if (!strcmp(cfg_value("TOTK_FIRST_PERSON_VIEW"), "facing"))
            opt_slider("TOTK_FIRST_PERSON_FOLLOW_MS", UI_MENU_FIRST_PERSON_FOLLOW_MS, 100, 3000,
                       UI_MENU_FIRST_PERSON_FOLLOW_MS_DESC, 50, "%.0f ms");
    }

    rows_freecam();
    rows_poses();
    opt_end();
}

static void rows_freecam(void) {
    // 1. Live Status & Controls
    opt_group(UI_MENU_GRP_FC_STATUS);
    FreecamTelemetry tm = {};
    freecam_get_telemetry(&tm);
    static const UiTextId st_names[] = {UI_MENU_FC_ST_OFF, UI_MENU_FC_ST_FLY, UI_MENU_FC_ST_LOCK};
    char st_val[96], st_sub[160];
    snprintf(st_val, sizeof st_val, "%s%s", menu_text(st_names[tm.state % 3]), tm.orbit ? menu_text(UI_MENU_FC_ST_ORBIT) : "");
    if (tm.started && tm.state != FREECAM_OFF)
        snprintf(st_sub, sizeof st_sub, "Yaw %.0f  Pitch %.0f  Roll %.0f deg  FOV %.0f  %.1f m/s",
                 tm.yaw_deg, tm.pitch_deg, tm.roll_deg, tm.fov_deg, tm.speed);
    else
        snprintf(st_sub, sizeof st_sub, "%s", menu_text(UI_MENU_FC_CONTROLS));
    opt_text_row("##cam_status", menu_text(UI_MENU_FC_STATE), st_val, st_sub, menu_text(UI_MENU_FC_STATE_DESC), false);
    if (freecam_available()) {
        if (opt_button("##cam_cycle", UI_MENU_CAM_MODE, UI_MENU_CAM_MODE_DESC)) freecam_switch();
        if (tm.state == FREECAM_OFF) opt_disable_next(UI_FREECAM_NEEDED);
        if (opt_button("##cam_leave", UI_MENU_CAM_LEAVE, UI_MENU_CAM_LEAVE_DESC)) freecam_leave();
        if (opt_button("##cam_reset_pose", UI_MENU_CAM_RESET_POSE, UI_MENU_CAM_RESET_POSE_DESC)) {
            freecam_reset_pose();
            cfg_set("TOTK_FREECAM_ROLL", "0");
            cfg_set("TOTK_FREECAM_FOV", "0");
        }
        if (!freecam_warp_can_undo()) opt_disable_next(UI_FREECAM_UNDO_NONE);
        if (opt_button("##cam_warp_undo", UI_MENU_CAM_WARP_UNDO, UI_MENU_CAM_WARP_UNDO_DESC)) freecam_warp_undo();
    }
    if (true_pause_supported() &&
        opt_button("##cam_pause", UI_MENU_PAUSE_NOW, UI_MENU_PAUSE_NOW_DESC,
                   menu_text(true_pause_active() ? UI_MENU_ON : UI_MENU_OFF)))
        true_pause_toggle();
    if (true_pause_supported()) {
        if (!freecam_available()) opt_disable_next(UI_MENU_FREECAM_OFF_NOTE);
        opt_toggle("TOTK_FREECAM_PAUSE", UI_MENU_FREECAM_PAUSE, UI_MENU_FREECAM_PAUSE_DESC);
    }
    int fc_supported = rt_game_version == 121 || rt_game_version == 143;
    if (!fc_supported) opt_disable_next(UI_MENU_FREECAM_PAD_V143);
    opt_toggle("TOTK_FREECAM_PATCH", UI_MENU_FREECAM, UI_MENU_FREECAM_DESC);

    // 2. Lens & Framing
    opt_group(UI_MENU_GRP_FC_LENS);
    char roll_note[64];
    if (tm.state != FREECAM_OFF && tm.started)
        snprintf(roll_note, sizeof roll_note, "Live roll: %.0f deg", tm.roll_deg);
    else
        snprintf(roll_note, sizeof roll_note, "Applies while Free Camera is on");
    if (opt_slider("TOTK_FREECAM_ROLL", UI_MENU_CAM_ROLL, -180, 180, UI_MENU_CAM_ROLL_DESC, 1, "%.0f deg", roll_note) &&
        fabs(cfg_double("TOTK_FREECAM_ROLL")) < 0.5)
        freecam_reset_roll();
    if (opt_button("##cam_reset_roll", UI_MENU_CAM_RESET_ROLL, UI_MENU_CAM_RESET_ROLL_DESC)) {
        freecam_reset_roll();
        cfg_set("TOTK_FREECAM_ROLL", "0");
    }
    opt_slider("TOTK_FREECAM_FOV", UI_MENU_CAM_FOV, 0, 120, UI_MENU_CAM_FOV_DESC, 1, "%.0f deg");
    static const UiTextId scopes[] = {UI_MENU_CAM_SCOPE_OFF, UI_MENU_CAM_SCOPE_FC, UI_MENU_CAM_SCOPE_ALWAYS};
    opt_choice("TOTK_FREECAM_HIDE_HUD", UI_MENU_CAM_HIDE_HUD, scopes, 3, UI_MENU_CAM_HIDE_HUD_DESC);
    opt_toggle("TOTK_HUD_TOGGLE_AUTO", UI_MENU_HUD_TOGGLE_AUTO, UI_MENU_HUD_TOGGLE_AUTO_DESC);

    static const UiTextId guides[] = {UI_MENU_CAM_SCOPE_OFF, UI_MENU_CAM_GUIDES_THIRDS, UI_MENU_CAM_GUIDES_GOLDEN,
                                      UI_MENU_CAM_GUIDES_CROSS};
    opt_choice("TOTK_FREECAM_GUIDES", UI_MENU_CAM_GUIDES, guides, 4, UI_MENU_CAM_GUIDES_DESC);
    opt_toggle("TOTK_FREECAM_READOUT", UI_MENU_CAM_READOUT, UI_MENU_CAM_READOUT_DESC);
    opt_toggle("TOTK_FREECAM_DOLLY_ZOOM", UI_MENU_CAM_DOLLY, UI_MENU_CAM_DOLLY_DESC);
    opt_slider("TOTK_FREECAM_SWAY", UI_MENU_CAM_SWAY, 0, 100, UI_MENU_CAM_SWAY_DESC, 5, "%.0f %%");

    // Photos: what a screenshot is (screenshot.c), and the free camera's photo buttons
    opt_group(UI_MENU_GRP_PHOTOS);
    opt_toggle("TOTK_FREECAM_PHOTO_BUTTONS", UI_MENU_PHOTO_BUTTONS, UI_MENU_PHOTO_BUTTONS_DESC);
    static const UiTextId shot_sizes[] = {UI_MENU_SHOT_SIZE_WINDOW, UI_MENU_SHOT_SIZE_GAME};
    opt_choice("TOTK_SCREENSHOT_SIZE", UI_MENU_SHOT_SIZE, shot_sizes, 2, UI_MENU_SHOT_SIZE_DESC);
    static const UiTextId crops[] = {UI_MENU_CAM_SCOPE_OFF, UI_MENU_SHOT_CROP_SQUARE, UI_MENU_SHOT_CROP_4X5,
                                     UI_MENU_SHOT_CROP_9X16, UI_MENU_SHOT_CROP_4X3, UI_MENU_SHOT_CROP_21X9};
    opt_choice("TOTK_SCREENSHOT_CROP", UI_MENU_SHOT_CROP, crops, 6, UI_MENU_SHOT_CROP_DESC);
    opt_slider("TOTK_SCREENSHOT_TIMER", UI_MENU_SHOT_TIMER, 0, 10, UI_MENU_SHOT_TIMER_DESC, 1, "%.0f s");
    opt_toggle("TOTK_SCREENSHOT_CLEAN", UI_MENU_SHOT_CLEAN, UI_MENU_SHOT_CLEAN_DESC);
    opt_toggle("TOTK_SCREENSHOT_HIDE_HUD", UI_MENU_SHOT_HIDE_HUD, UI_MENU_SHOT_HIDE_HUD_DESC);
    opt_toggle("TOTK_PAD_PHOTO_FULL", UI_MENU_PAD_PHOTO_FULL, UI_MENU_PAD_PHOTO_FULL_DESC);
    static ActionNote shots_note;
    if (opt_button("##shots_open", UI_MENU_SHOT_OPEN, UI_MENU_SHOT_OPEN_DESC, action_value(shots_note, UI_MENU_SHOT_OPEN)) &&
        !screenshot_open_folder())
        action_done(shots_note, false);   // success shows as the opened folder

    // 3. Flight & Feel
    opt_group(UI_MENU_GRP_FC_FLIGHT);
    opt_toggle("TOTK_FREECAM_ORBIT", UI_MENU_CAM_ORBIT, UI_MENU_CAM_ORBIT_DESC);
    opt_slider("TOTK_FREECAM_ORBIT_SPEED", UI_MENU_CAM_ORBIT_SPD, -90, 90, UI_MENU_CAM_ORBIT_SPD_DESC, 1, "%+.0f deg/s");
    opt_toggle("TOTK_FREECAM_FOLLOW", UI_MENU_CAM_FOLLOW, UI_MENU_CAM_FOLLOW_DESC);
    opt_toggle("TOTK_FREECAM_LOOK_AT", UI_MENU_CAM_LOOK_AT, UI_MENU_CAM_LOOK_AT_DESC);
    rows_camera_subject();
    static const UiTextId player_looks[] = {UI_MENU_CAM_SCOPE_OFF, UI_MENU_CAM_PLAYER_LOOK_EYES,
                                            UI_MENU_CAM_PLAYER_LOOK_HEAD};
    opt_choice("TOTK_FREECAM_PLAYER_LOOK", UI_MENU_CAM_PLAYER_LOOK, player_looks, 3, UI_MENU_CAM_PLAYER_LOOK_DESC);
    opt_toggle("TOTK_FREECAM_LEVEL_FLIGHT", UI_MENU_CAM_LEVEL, UI_MENU_CAM_LEVEL_DESC);
    opt_toggle("TOTK_FREECAM_WALLS", UI_MENU_CAM_WALLS, UI_MENU_CAM_WALLS_DESC);
    opt_slider("TOTK_FREECAM_SMOOTH", UI_MENU_CAM_SMOOTH, 0, 95, UI_MENU_CAM_SMOOTH_DESC, 5, "%.0f %%");
    opt_slider("TOTK_FREECAM_MOVE_SPEED", UI_MENU_CAM_MOVE_SPD, 10, 500, UI_MENU_CAM_MOVE_SPD_DESC, 10, "%.0f %%");
    opt_slider("TOTK_FREECAM_TURN_SPEED", UI_MENU_CAM_TURN_SPD, 10, 300, UI_MENU_CAM_TURN_SPD_DESC, 10, "%.0f %%");
    opt_toggle("TOTK_FREECAM_INVERT_Y", UI_MENU_CAM_INVERT_Y, UI_MENU_CAM_INVERT_Y_DESC);

    // Saved views (freecam-views.txt)
    opt_group(UI_MENU_GRP_FC_VIEWS);
    static int view_sel;
    char view_names[FREECAM_VIEWS][64];
    const char *vn[FREECAM_VIEWS];
    for (int i = 0; i < FREECAM_VIEWS; i++) {
        snprintf(view_names[i], sizeof view_names[i],
                 menu_text(freecam_view_saved(i) ? UI_MENU_CAM_VIEW_SET : UI_MENU_CAM_VIEW_EMPTY), i + 1);
        vn[i] = view_names[i];
    }
    opt_pick_text("##cam_view", menu_text(UI_MENU_CAM_VIEW), vn, FREECAM_VIEWS, &view_sel, menu_text(UI_MENU_CAM_VIEW_DESC));
    static ActionNote view_note;
    if (opt_button("##cam_view_go", UI_MENU_CAM_VIEW_GO, UI_MENU_CAM_VIEW_GO_DESC)) freecam_view_go(view_sel);
    if (opt_button("##cam_view_save", UI_MENU_CAM_VIEW_SAVE, UI_MENU_CAM_VIEW_SAVE_DESC, action_value(view_note, UI_MENU_CAM_VIEW_SAVED)))
        action_done(view_note, freecam_view_save(view_sel) != 0);

    // 4. Time Scale (Safe Slow-Mo)
    opt_group(UI_MENU_GRP_FC_TIME);
    opt_slider("TOTK_FREECAM_TIME_SCALE", UI_MENU_CAM_TIME_SCALE, 15, 200, UI_MENU_CAM_TIME_SCALE_DESC, 5, "%.0f %%");
    static const UiTextId tscopes[] = {UI_MENU_CAM_SCOPE_FC, UI_MENU_CAM_SCOPE_ALWAYS};
    opt_choice("TOTK_FREECAM_TIME_SCOPE", UI_MENU_CAM_TIME_SCOPE, tscopes, 2, UI_MENU_CAM_TIME_SCOPE_DESC);

    // 5. Keyframe Spline Paths (freecam-paths/*.path)
    rows_camera_paths();
    rows_camera_flight();

    // 6. Photo-Mode Bokeh Depth of Field
    opt_group(UI_MENU_GRP_FC_DOF);
    opt_choice("TOTK_DOF_ENABLE", UI_MENU_DOF_ENABLE, scopes, 3, UI_MENU_DOF_ENABLE_DESC);
    static const UiTextId dof_styles[] = {UI_MENU_DOF_STYLE_DISC, UI_MENU_DOF_STYLE_GAUSSIAN, UI_MENU_DOF_STYLE_HEX,
                                          UI_MENU_DOF_STYLE_ANAMORPHIC, UI_MENU_DOF_STYLE_RING};
    opt_choice("TOTK_DOF_STYLE", UI_MENU_DOF_STYLE, dof_styles, 5, UI_MENU_DOF_STYLE_DESC);
    static const UiTextId dof_modes[] = {UI_MENU_DOF_AUTO, UI_MENU_DOF_MANUAL, UI_MENU_DOF_LINK};
    opt_choice("TOTK_DOF_FOCUS_MODE", UI_MENU_DOF_MODE, dof_modes, 3, UI_MENU_DOF_MODE_DESC);
    opt_slider("TOTK_DOF_FOCUS_DIST", UI_MENU_DOF_DIST, 0.5f, 200.0f, UI_MENU_DOF_DIST_DESC, 0.5f, "%.1f m");
    // Measure: the distance at the centre of the frame (what the auto-focus would pick, without its easing) becomes the
    // manual focus distance, and the focus mode switches to manual so it stays there while the camera moves. The value
    // column says what was set, or why nothing was, for a few seconds.
    static uint64_t measure_until;
    static char measure_note[64];
    if (plat_now_ns() > measure_until) measure_note[0] = 0;
    if (opt_button("##dof_measure", UI_MENU_DOF_MEASURE, UI_MENU_DOF_MEASURE_DESC, measure_note)) {
        float d = vk_dof_measure_lock();
        if (d > 0.0f) {
            opt_save_soon();
            snprintf(measure_note, sizeof measure_note, menu_text(UI_MENU_DOF_MEASURE_DONE), d);
        } else {
            snprintf(measure_note, sizeof measure_note, "%s", menu_text(UI_MENU_DOF_MEASURE_OFF));
        }
        measure_until = plat_now_ns() + 4000000000ull;
    }
    // Reset: the focus distance back to its default (the key leaves totk.ini); the focus mode stays as it is.
    const CfgMeta *dist_meta = cfg_meta("TOTK_DOF_FOCUS_DIST");
    char def_note[24] = "";
    if (dist_meta && dist_meta->def[0]) snprintf(def_note, sizeof def_note, "%.1f m", strtod(dist_meta->def, nullptr));
    if (opt_button("##dof_reset_dist", UI_MENU_DOF_RESET_DIST, UI_MENU_DOF_RESET_DIST_DESC, def_note)) {
        const char *k = "TOTK_DOF_FOCUS_DIST";
        cfg_reset(&k, 1);
        opt_save_soon();
    }
    opt_slider("TOTK_DOF_APERTURE", UI_MENU_DOF_APERTURE, 1.4f, 16.0f, UI_MENU_DOF_APERTURE_DESC, 0.2f, "f/%.1f");
    opt_slider("TOTK_DOF_MAX_BLUR", UI_MENU_DOF_BLUR, 4, 32, UI_MENU_DOF_BLUR_DESC, 1, "%.0f px");
    opt_slider("TOTK_DOF_NEAR_BLUR", UI_MENU_DOF_NEAR, 0, 100, UI_MENU_DOF_NEAR_DESC, 5, "%.0f %%");
    opt_slider("TOTK_DOF_BOKEH_GAIN", UI_MENU_DOF_BOKEH, 0, 100, UI_MENU_DOF_BOKEH_DESC, 5, "%.0f %%");
}

// Play time across runs (playtime.c), read only. Hidden while it is not counted (no profile directory).
static void row_play_time(void) {
    uint64_t total, session;
    if (!playtime_get(&total, &session)) return;
    char value[64], run[64], note[96];
    snprintf(value, sizeof value, menu_text(UI_MENU_PLAY_TIME_HM), (unsigned long long)(total / 3600),
             (unsigned)(total / 60 % 60));
    snprintf(run, sizeof run, menu_text(UI_MENU_PLAY_TIME_HM), (unsigned long long)(session / 3600),
             (unsigned)(session / 60 % 60));
    snprintf(note, sizeof note, menu_text(UI_MENU_PLAY_TIME_SESSION), run);
    opt_text_row("##play_time", menu_text(UI_MENU_PLAY_TIME), value, note, menu_text(UI_MENU_PLAY_TIME_DESC), false);
}

// Updates (update.c, installer/selfupdate.py), under tab_general's Automatic updates row: what the last check found
// and the action that fits it: Check for updates, Download update, Open the release page (a release with no small
// update for this install) or Install now, which asks first (restart_confirm with restart_update). The buttons wait
// while a check or download runs. An install without the setup's build kit gets the line that says why instead, and a
// game RecompLauncher started the line that the launcher keeps it up to date.
static bool restart_update;
static bool rows_updates(bool switched_on) {
    if (update_launcher_managed()) {
        opt_text(UI_MENU_UPDATE_LAUNCHER);
        return false;
    }
    if (!update_supported()) {
        opt_text(UI_MENU_UPDATE_UNSUPPORTED);
        return false;
    }
    UpdateStatus st;
    update_status(&st);
    if (switched_on && !st.running && st.state != UPDATE_READY)
        update_run("prepare");   // Automatic updates switched on: the first download need not wait for the next start
    char version[sizeof st.latest];
    const char *release = st.latest[0] ? st.latest : st.local;
    snprintf(version, sizeof version, "%.*s", (int)strspn(release, "0123456789."), release);
    char value[128] = "", note[352] = "";
    switch (st.state) {
    case UPDATE_NONE: snprintf(value, sizeof value, "%s", menu_text(UI_MENU_UPDATE_NEVER)); break;
    case UPDATE_CHECKING: snprintf(value, sizeof value, "%s", menu_text(UI_MENU_UPDATE_CHECKING)); break;
    case UPDATE_CURRENT: snprintf(value, sizeof value, menu_text(UI_MENU_UPDATE_CURRENT), version); break;
    case UPDATE_AVAILABLE:
        snprintf(value, sizeof value, menu_text(UI_MENU_UPDATE_AVAILABLE), version);
        if (st.full_only) snprintf(note, sizeof note, "%s", menu_text(UI_MENU_UPDATE_FULL_ONLY));
        break;
    case UPDATE_DOWNLOADING:
        snprintf(value, sizeof value, menu_text(UI_MENU_UPDATE_DOWNLOADING), version,
                 st.size ? (int)(st.done * 100 / st.size) : 0);
        break;
    case UPDATE_STAGING: snprintf(value, sizeof value, menu_text(UI_MENU_UPDATE_STAGING), version); break;
    case UPDATE_READY: snprintf(value, sizeof value, menu_text(UI_MENU_UPDATE_READY), version); break;
    case UPDATE_INSTALLING: snprintf(value, sizeof value, menu_text(UI_MENU_UPDATE_INSTALLING), version); break;
    case UPDATE_ERROR:
    case UPDATE_UNSUPPORTED: snprintf(value, sizeof value, "%s", menu_text(UI_MENU_UPDATE_FAILED)); break;
    }
    if (st.state == UPDATE_UNSUPPORTED)
        snprintf(note, sizeof note, "%s", st.error);
    else if (st.state == UPDATE_ERROR || (st.full_only && st.error[0]))   // update.c: the history of failures
        snprintf(note, sizeof note, "%.300s (logs/update-fail.log)", st.error);
    opt_text_row("##update_status", menu_text(UI_MENU_UPDATE_STATUS), value, note[0] ? note : nullptr,
                 menu_text(UI_MENU_UPDATE_STATUS_DESC), false);
    // What's new: the changes of every release since the installed one (update.c update_notes), shown whole in the
    // description pane; A opens the release page, which has them with their links and technical detail.
    char top[64];
    if (const char *notes = update_notes(top, sizeof top)) {
        static char text[72 * 1024];
        snprintf(text, sizeof text, "%s\n\n%s", menu_text(UI_MENU_UPDATE_NOTES_DESC), notes);
        opt_long_desc_next(text);
        if (opt_text_row("##update_notes", menu_text(UI_MENU_UPDATE_NOTES), top, nullptr,
                         menu_text(UI_MENU_UPDATE_NOTES_DESC), false) == 2 && st.url[0])
            plat_open_url(st.url);
    }
    if (st.running) opt_disable_next(UI_MENU_UPDATE_BUSY);
    if (opt_button("##update_check", UI_MENU_UPDATE_CHECK, UI_MENU_UPDATE_CHECK_DESC) && !st.running)
        update_run("check");
    bool ask = false;
    if (st.state == UPDATE_AVAILABLE && st.full_only && st.url[0]) {
        if (opt_button("##update_page", UI_MENU_UPDATE_PAGE, UI_MENU_UPDATE_PAGE_DESC)) plat_open_url(st.url);
    } else if (st.state == UPDATE_AVAILABLE) {
        if (st.running) opt_disable_next(UI_MENU_UPDATE_BUSY);
        if (opt_button("##update_download", UI_MENU_UPDATE_DOWNLOAD, UI_MENU_UPDATE_DOWNLOAD_DESC) && !st.running)
            update_run("prepare");
    } else if (st.state == UPDATE_READY) {
        ask = opt_button("##update_install", UI_MENU_UPDATE_INSTALL, UI_MENU_UPDATE_INSTALL_DESC);
    }
    return ask;
}

// The General tab's menu colour rows: the ten palette slots (menu_palette.h) as swatch + #RRGGBB entries. The palette
// shown is TOTK_MENU_COLORS when it holds all ten slots, the current theme's own colours otherwise (menu_palette_
// effective); setting one writes the whole palette back and switches the theme to custom (menu_colors_apply), so the
// rows always show and edit what the menu draws.
static const UiTextId k_col_labels[MENU_PALETTE_SLOTS] = {
    UI_MENU_COL_BACKGROUND,   UI_MENU_COL_PANEL,       UI_MENU_COL_PANEL_HOVER, UI_MENU_COL_PANEL_ACTIVE,
    UI_MENU_COL_HEADER,       UI_MENU_COL_TEXT,        UI_MENU_COL_TEXT_MUTED,  UI_MENU_COL_ACCENT,
    UI_MENU_COL_SEPARATOR,    UI_MENU_COL_WARN,
};
static const UiTextId k_col_descs[MENU_PALETTE_SLOTS] = {
    UI_MENU_COL_BACKGROUND_DESC,   UI_MENU_COL_PANEL_DESC,       UI_MENU_COL_PANEL_HOVER_DESC,
    UI_MENU_COL_PANEL_ACTIVE_DESC, UI_MENU_COL_HEADER_DESC,      UI_MENU_COL_TEXT_DESC,
    UI_MENU_COL_TEXT_MUTED_DESC,   UI_MENU_COL_ACCENT_DESC,      UI_MENU_COL_SEPARATOR_DESC,
    UI_MENU_COL_WARN_DESC,
};
static const char *const k_col_ids[MENU_PALETTE_SLOTS] = {"##menu_col_background", "##menu_col_panel",
                                                          "##menu_col_panel_hover", "##menu_col_panel_active",
                                                          "##menu_col_header", "##menu_col_text",
                                                          "##menu_col_text_muted", "##menu_col_accent",
                                                          "##menu_col_separator", "##menu_col_warn"};

static void row_menu_colours(void) {
    opt_group(UI_MENU_GRP_MENU_COLORS);
    opt_text(UI_MENU_COL_NOTE);
    uint32_t pal[MENU_PALETTE_SLOTS];
    menu_palette_effective(pal);
    for (int i = 0; i < MENU_PALETTE_SLOTS; i++) {
        char hex[16];
        if (opt_color_row(k_col_ids[i], k_col_labels[i], k_col_descs[i], pal[i], hex, sizeof hex)) {
            uint32_t v;
            if (menu_palette_parse_one(hex, &v)) {
                pal[i] = v;
                menu_colors_apply(pal);
            }
        }
    }
}

// The General tab's saved palettes: menu-presets/*.ini (menu_palette.c). Save writes the ten colours the rows show
// under a free palette_NN.ini name; the picker loads one (the theme switches to custom); Delete removes the selected
// file. The folder is read when the tab first shows and after a save or a delete.
enum { MAX_MENU_PRESETS = 64 };
static char g_menu_presets[MAX_MENU_PRESETS][128];
static int g_menu_preset_count = -1, g_menu_preset_sel = 0;

static void row_menu_presets(void) {
    if (g_menu_preset_count < 0) g_menu_preset_count = menu_preset_list(g_menu_presets, MAX_MENU_PRESETS);
    if (g_menu_preset_sel >= g_menu_preset_count) g_menu_preset_sel = 0;
    char colors[96];
    uint32_t pal[MENU_PALETTE_SLOTS];
    menu_palette_effective(pal);
    menu_palette_format(colors, sizeof colors, pal);
    if (g_menu_preset_count > 0) {
        const char *pn[MAX_MENU_PRESETS];
        for (int i = 0; i < g_menu_preset_count; i++) pn[i] = g_menu_presets[i];
        if (opt_pick_text("##menu_preset_pick", menu_text(UI_MENU_MENU_PRESET_LOAD), pn, g_menu_preset_count,
                          &g_menu_preset_sel, menu_text(UI_MENU_MENU_PRESET_LOAD_DESC))) {
            if (menu_preset_load_colors(g_menu_presets[g_menu_preset_sel], pal))
                menu_colors_apply(pal);
            else
                menu_toast(UI_MENU_MENU_PRESET_BAD, 2500);
        }
    } else {
        opt_text(UI_MENU_MENU_PRESET_NONE);
    }
    char save_name[64];
    next_free_name("palette_%02d.ini", g_menu_presets[0], sizeof g_menu_presets[0], g_menu_preset_count, save_name,
                   sizeof save_name);
    if (save_name[0] &&
        opt_button("##menu_preset_save", UI_MENU_MENU_PRESET_SAVE, UI_MENU_MENU_PRESET_SAVE_DESC, save_name) &&
        menu_preset_save(save_name, colors)) {
        g_menu_preset_count = menu_preset_list(g_menu_presets, MAX_MENU_PRESETS);
        for (int i = 0; i < g_menu_preset_count; i++)
            if (!strcasecmp(g_menu_presets[i], save_name)) g_menu_preset_sel = i;   // the picker shows the file just saved
    }
    if (g_menu_preset_count > 0 &&
        opt_button("##menu_preset_delete", UI_MENU_MENU_PRESET_DELETE, UI_MENU_MENU_PRESET_DELETE_DESC,
                   g_menu_presets[g_menu_preset_sel]) &&
        menu_preset_delete(g_menu_presets[g_menu_preset_sel])) {
        g_menu_preset_count = menu_preset_list(g_menu_presets, MAX_MENU_PRESETS);
        if (g_menu_preset_sel >= g_menu_preset_count) g_menu_preset_sel = 0;
    }
}

// The General tab's font row: a .ttf or .otf from the fonts folder next to totk.exe, or the built-in Roboto when
// TOTK_MENU_FONT is empty. The folder is read once a second while the tab shows, so a file copied in while the menu is
// open appears without reopening it. A chosen file that is gone keeps its name as the value with a note; a file the
// font parser cannot read falls back to the built-in font with a log line (fonts_up).
enum { MAX_MENU_FONTS = 64 };

static int menu_font_list(char names[][128], int max) {
    int n = 0;
#ifdef _WIN32
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA("fonts\\*", &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            size_t l = strlen(fd.cFileName);
            int ttf = l > 4 && !strcasecmp(fd.cFileName + l - 4, ".ttf");
            int otf = l > 4 && !strcasecmp(fd.cFileName + l - 4, ".otf");
            if ((ttf || otf) && n < max) snprintf(names[n++], 128, "%s", fd.cFileName);
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
#else
    DIR *d = opendir("fonts");
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) && n < max) {
            size_t l = strlen(e->d_name);
            if (l > 4 && (!strcasecmp(e->d_name + l - 4, ".ttf") || !strcasecmp(e->d_name + l - 4, ".otf")))
                snprintf(names[n++], 128, "%s", e->d_name);
        }
        closedir(d);
    }
#endif
    qsort(names, (size_t)n, sizeof names[0], [](const void *a, const void *b) {
        return strcmp((const char *)a, (const char *)b);   // inline char[128] names, not pointers
    });
    return n;
}

static void row_menu_font(void) {
    opt_group(UI_MENU_GRP_MENU_FONT);
    static char files[MAX_MENU_FONTS][128];
    static int count = -1, last_frame = -2;
    static double next_list;
    int frame = ImGui::GetFrameCount();
    double now = ImGui::GetTime();
    if ((frame != last_frame && frame != last_frame + 1) || now >= next_list) {
        count = menu_font_list(files, MAX_MENU_FONTS);
        next_list = now + 1.0;
    }
    last_frame = frame;
    const char *vals[MAX_MENU_FONTS + 1], *names[MAX_MENU_FONTS + 1];
    vals[0] = "", names[0] = menu_text(UI_MENU_FONT_BUILTIN);
    for (int i = 0; i < count; i++) vals[i + 1] = names[i + 1] = files[i];
    // A chosen file that is no longer in the folder keeps its name as the value (the row shows it as it is) with a
    // note saying where it should be; an empty folder notes itself instead.
    const char *note = nullptr;
    if (count == 0) {
        note = menu_text(UI_MENU_FONT_EMPTY);
    } else {
        const char *cur = cfg_value("TOTK_MENU_FONT");
        if (cur && *cur) {
            int found = 0;
            for (int i = 0; i < count; i++)
                if (!strcmp(files[i], cur)) found = 1;
            if (!found) note = menu_text(UI_MENU_FONT_MISSING);
        }
    }
    opt_choice_list("TOTK_MENU_FONT", UI_MENU_MENU_FONT, vals, names, count + 1, UI_MENU_MENU_FONT_DESC, -1, note);
}

// Menu language: the catalog's languages, then each language a translation file in lang/ adds (ui_text_user.c).
// The note under the value credits the people who wrote the file the menu shows now.
static void row_menu_lang() {
    static const char *const codes[] = {"en", "ru", "pt-BR", "zh-Hans", "zh-Hant", "de", "fr", "es", "it", "nl", "ja",
                                        "ko", "vi"};
    enum { N_BUILTIN = sizeof codes / sizeof *codes, MAX = N_BUILTIN + 33 };
    const char *vals[MAX], *names[MAX];
    int n = 0;
    vals[n] = "", names[n++] = menu_text(UI_MENU_MENU_LANG_AUTO);
    for (int i = 0; i < N_BUILTIN; i++) vals[n] = codes[i], names[n++] = menu_lang_name(codes[i]);
    for (int i = 0; i < ui_text_user_count() && n < MAX; i++) {
        const UiUserLang *u = ui_text_user_at(i);
        if (!u->builtin) vals[n] = u->code, names[n++] = u->name;
    }
    static char note[256];
    const UiUserLang *cur = ui_text_user_find(menu_text_lang());
    if (cur && *cur->translators) snprintf(note, sizeof note, menu_text(UI_MENU_TRANSLATION_BY), cur->translators);
    opt_choice_list("TOTK_MENU_LANG", UI_MENU_MENU_LANG, vals, names, n, UI_MENU_MENU_LANG_DESC, -1,
                    cur && *cur->translators ? note : nullptr);
}

// Community translations: how to write one, a row per file in lang/ with its coverage and its credits, and the
// export, reload and folder actions a translator needs while working.
static void rows_translations() {
    static ActionNote export_note, open_note;
    opt_group(UI_MENU_GRP_TRANSLATIONS);
    opt_text(UI_MENU_TRANSLATIONS_HOWTO);
    const int total = UI_MENU_LAST_ID - UI_MENU_FIRST + 1;
    for (int i = 0; i < ui_text_user_count(); i++) {
        const UiUserLang *u = ui_text_user_at(i);
        char id[64], value[64], note[96], desc[768];
        snprintf(id, sizeof id, "##lang_%d", i);
        snprintf(value, sizeof value, menu_text(UI_MENU_TRANSLATION_COUNT), u->strings, total);
        snprintf(note, sizeof note, menu_text(UI_MENU_TRANSLATION_SKIPPED), u->skipped);
        int k = snprintf(desc, sizeof desc, menu_text(UI_MENU_TRANSLATION_ROW_DESC),
                         *u->translators ? u->translators : "?", u->file);
        if (*u->discord && k > 0 && k < (int)sizeof desc) snprintf(desc + k, sizeof desc - k, " (Discord: %s)", u->discord);
        // A file with credits alone names the people behind a built-in language: it has no texts to count.
        opt_text_row(id, u->name, u->strings ? value : nullptr, u->skipped ? note : nullptr, desc, false);
    }
    char path[PLAT_PATH_MAX];
    if (opt_button("##lang_export", UI_MENU_TRANSLATION_EXPORT, UI_MENU_TRANSLATION_EXPORT_DESC,
                   action_value(export_note, UI_MENU_TRANSLATION_EXPORTED)))
        action_done(export_note, ui_text_user_export(menu_text_lang(), path, sizeof path));
    if (opt_button("##lang_reload", UI_MENU_TRANSLATION_RELOAD, UI_MENU_TRANSLATION_RELOAD_DESC)) {
        ui_text_user_reload();   // menu_text resolves the menu language again (ui_text_user_generation)
    }
    if (opt_button("##lang_open", UI_MENU_TRANSLATION_OPEN, UI_MENU_TRANSLATION_OPEN_DESC,
                   action_value(open_note, UI_MENU_TRANSLATION_OPEN)) && ui_text_user_dir(path, sizeof path)) {
        plat_file_mkdir_p(path);
        if (!plat_open_folder(path)) action_done(open_note, false);
    }
}

// General: how the game runs, the game's own language and the menu language. The Game and Menu tabs were two and six
// rows and each held half of "the things that are neither picture nor input".
static void tab_general(float scale) {
    opt_begin("##general", scale);

    opt_group(UI_MENU_GRP_LANGUAGE);
    row_game_lang();
    row_pt_br_import();
    row_menu_lang();
    rows_translations();

    // A picture of the player's own behind the menu (ui/menu_bg.cpp), and the menu's colour theme. The folder is read
    // when the tab first shows and on Reload list, not every frame.
    opt_group(UI_MENU_GRP_MENU_BG);
    {
        static const UiTextId themes[] = {UI_MENU_THEME_DEFAULT, UI_MENU_THEME_ZONAI, UI_MENU_THEME_SHEIKAH,
                                          UI_MENU_THEME_BLOOD_MOON, UI_MENU_THEME_LIGHT, UI_MENU_THEME_RK,
                                          UI_MENU_THEME_CUSTOM};
        opt_choice("TOTK_MENU_THEME", UI_MENU_THEME, themes, 7, UI_MENU_THEME_DESC);
    }
    {
        static char files[MENU_BG_MAX_FILES][128];
        static int count = -1;
        if (count < 0) count = menu_bg_list(files, MENU_BG_MAX_FILES);
        const char *vals[MENU_BG_MAX_FILES + 1], *names[MENU_BG_MAX_FILES + 1];
        vals[0] = "off", names[0] = menu_text(UI_MENU_MENU_BG_OFF);
        for (int i = 0; i < count; i++) vals[i + 1] = names[i + 1] = files[i];
        const char *err = menu_bg_error();
        opt_choice_list("TOTK_MENU_BG", UI_MENU_MENU_BG, vals, names, count + 1, UI_MENU_MENU_BG_DESC, -1,
                        *err ? err : count ? nullptr : menu_text(UI_MENU_MENU_BG_EMPTY));
        static const UiTextId fits[] = {UI_MENU_MENU_BG_COVER, UI_MENU_MENU_BG_CONTAIN, UI_MENU_MENU_BG_STRETCH};
        opt_choice("TOTK_MENU_BG_FIT", UI_MENU_MENU_BG_FIT, fits, 3, UI_MENU_MENU_BG_FIT_DESC);
        opt_slider("TOTK_MENU_BG_DIM", UI_MENU_MENU_BG_DIM, 0, 90, UI_MENU_MENU_BG_DIM_DESC, 5, "%.0f %%");
        opt_slider("TOTK_MENU_BG_BLUR", UI_MENU_MENU_BG_BLUR, 0, 40, UI_MENU_MENU_BG_BLUR_DESC, 2, "%.0f px");
        if (opt_button("##menu_bg_reload", UI_MENU_MENU_BG_RELOAD, UI_MENU_MENU_BG_RELOAD_DESC))
            count = menu_bg_list(files, MENU_BG_MAX_FILES);
    }

    // The menu's own colours (the Custom theme's ten slots, menu_palette.h), the palettes saved from them, and the
    // font that draws the menu. The folders are read when the tab first shows and on the buttons, not every frame.
    row_menu_colours();
    row_menu_presets();
    row_menu_font();

    // Running in the background and the play time
    opt_group(UI_MENU_GRP_RUNNING);
    opt_toggle("TOTK_ASSUME_FOCUS", UI_MENU_ASSUME_FOCUS, UI_MENU_ASSUME_FOCUS_DESC);
    row_play_time();

    // What the game shares outside itself: Discord (coordinates and Companion shortcuts live on the Companion tab)
    opt_group(UI_MENU_GRP_INTEGRATIONS);
    opt_toggle("TOTK_DISCORD_RPC", UI_MENU_DISCORD_RPC, UI_MENU_DISCORD_RPC_DESC);

    opt_group(UI_MENU_GROUP_UPDATES);
    if (update_launcher_managed()) opt_disable_next(UI_MENU_UPDATE_LAUNCHER_SHORT);
    else if (!update_supported()) opt_disable_next(UI_MENU_UPDATE_NO_KIT);
    bool on = opt_toggle("TOTK_AUTO_UPDATE", UI_MENU_AUTO_UPDATE, UI_MENU_AUTO_UPDATE_DESC) &&
              cfg_bool("TOTK_AUTO_UPDATE");
    bool install = rows_updates(on);

    // Moved here from the title line, which now belongs to the tab strip: a bug report needs the port version and the
    // game update first, and this is where someone looks when asked for them.
    opt_group(UI_MENU_GRP_BUILD);
    char game[16], version[96];
    snprintf(game, sizeof game, "%d.%d.%d", rt_game_version / 100, rt_game_version / 10 % 10, rt_game_version % 10);
    snprintf(version, sizeof version, menu_text(UI_MENU_VERSION), rt_port_label, game);
    opt_text_row("##version", menu_text(UI_MENU_VERSION_LABEL), version, menu_text(UI_MENU_VERSION_NOTE),
                 menu_text(UI_MENU_VERSION_DESC), false);

    opt_end();
    if (install) {
        restart_update = true;
        ask_popup("##restart_confirm");   // drawn by layout_dock, at the level BeginPopupModal looks it up
    }
}

// Companion: shortcuts into the TotK Companion window (companion.c), its live running status, the map coordinates
// toggles, and the game's logs folder.
static void tab_companion(float scale) {
    static ActionNote open_note, log_note;
    static double next_poll = -1.0;
    static bool running = false;
    const bool supported = companion_supported() != 0;
    const double now = ImGui::GetTime();
    if (supported && (next_poll < 0.0 || now >= next_poll)) {
        running = companion_running() != 0;
        next_poll = now + 1.0;
    } else if (!supported) {
        running = false;
    }
    auto companion_row = [&](const char *id, UiTextId label, UiTextId desc, const char *page) {
        if (!supported) opt_disable_next(UI_MENU_COMPANION_NO_KIT);
        if (opt_button(id, label, desc, action_value(open_note, label)) && supported) {
            if (!companion_open(page)) action_done(open_note, false);
            next_poll = 0.0;
        }
    };

    opt_begin("##companion", scale);

    opt_group(UI_MENU_GRP_COMPANION_APP);
    companion_row("##companion_open", UI_MENU_COMPANION_OPEN, UI_MENU_COMPANION_OPEN_DESC, "home");
    {
        const UiTextId st = !supported                     ? UI_MENU_COMPANION_STATUS_UNAVAILABLE
                          : running && cfg_bool("TOTK_COORDS_FEED") ? UI_MENU_COMPANION_STATUS_CONNECTED
                          : running                        ? UI_MENU_COMPANION_STATUS_RUNNING
                                                           : UI_MENU_COMPANION_STATUS_NOT_RUNNING;
        opt_text_row("##companion_status", menu_text(UI_MENU_COMPANION_STATUS), menu_text(st),
                     supported ? nullptr : menu_text(UI_MENU_COMPANION_NO_KIT),
                     menu_text(UI_MENU_COMPANION_STATUS_DESC), false);
    }

    opt_group(UI_MENU_GRP_COMPANION_MAP);
    companion_row("##companion_map", UI_MENU_COMPANION_MAP, UI_MENU_COMPANION_MAP_DESC, "map");
    opt_toggle("TOTK_COORDS", UI_MENU_COORDS, UI_MENU_COORDS_DESC);
    opt_toggle("TOTK_COORDS_FEED", UI_MENU_COORDS_FEED, UI_MENU_COORDS_FEED_DESC);

    opt_group(UI_MENU_GRP_COMPANION_TOOLS);
    companion_row("##companion_saves", UI_MENU_COMPANION_SAVES, UI_MENU_COMPANION_SAVES_DESC, "saves");
    companion_row("##companion_mods", UI_MENU_COMPANION_MODS, UI_MENU_COMPANION_MODS_DESC, "mods");
    companion_row("##companion_wiki", UI_MENU_COMPANION_WIKI, UI_MENU_COMPANION_WIKI_DESC, "wiki");

    opt_group(UI_MENU_GRP_COMPANION_SUPPORT);
    companion_row("##companion_report", UI_MENU_COMPANION_REPORT, UI_MENU_COMPANION_REPORT_DESC, "report");
    if (opt_button("##companion_logs", UI_MENU_OPEN_LOG, UI_MENU_OPEN_LOG_DESC,
                   action_value(log_note, UI_MENU_OPEN_LOG))) {
        char dir[512];
        bool ok = sysinfo_log_folder(dir, sizeof dir) && plat_open_folder(dir);
        if (!ok) action_done(log_note, false);
    }

    opt_end();
}

// The output device row: System default (TOTK_AUDIO_DEVICE unset) and the playback devices SDL lists, by name. The list
// is read again when the tab comes into view and once a second while it shows, so a device plugged in or out appears
// without reopening the menu. A chosen device that is unplugged keeps its name as the value; the mixer plays on the
// system default meanwhile (audio_mixer.c output_worker).
enum { MAX_AUDIO_DEVICES = 16 };
static char g_audio_names[MAX_AUDIO_DEVICES][AUDIO_DEVICE_NAME_MAX];
static int g_audio_n;

static void row_audio_device(void) {
    static int last_frame = -2;
    static double next_list;
    int frame = ImGui::GetFrameCount();
    double now = ImGui::GetTime();
    if ((frame != last_frame && frame != last_frame + 1) || now >= next_list) {
        g_audio_n = audio_output_devices(g_audio_names, MAX_AUDIO_DEVICES);
        next_list = now + 1.0;
    }
    last_frame = frame;
    const char *vals[MAX_AUDIO_DEVICES + 1], *names[MAX_AUDIO_DEVICES + 1];
    vals[0] = "";
    names[0] = menu_text(UI_MENU_AUDIO_DEVICE_DEFAULT);
    for (int i = 0; i < g_audio_n; i++) vals[i + 1] = names[i + 1] = g_audio_names[i];
    int cur = strcmp(cfg_value("TOTK_AUDIO_DEVICE"), "default") ? -1 : 0;   // "default" in totk.ini is the first row
    opt_choice_list("TOTK_AUDIO_DEVICE", UI_MENU_AUDIO_DEVICE, vals, names, g_audio_n + 1, UI_MENU_AUDIO_DEVICE_DESC,
                    cur);
}

static void tab_sound(float scale) {
    opt_begin("##sound", scale);
    opt_group(UI_MENU_GRP_SOUND_OUT);
    opt_slider("TOTK_VOLUME", UI_MENU_VOLUME, 0, 200, UI_MENU_VOLUME_DESC, 5, "%.0f %%");
    row_audio_device();
    static const UiTextId channels[] = {UI_MENU_CHANNELS_AUTO, UI_MENU_CHANNELS_STEREO, UI_MENU_CHANNELS_51};
    opt_choice("TOTK_AUDIO_CHANNELS", UI_MENU_AUDIO_CHANNELS, channels, 3, UI_MENU_AUDIO_CHANNELS_DESC);
    opt_toggle("TOTK_BG_MUTE", UI_MENU_BG_MUTE, UI_MENU_BG_MUTE_DESC);
    opt_group(UI_MENU_GRP_MIX);
    opt_slider("TOTK_VOLUME_MUSIC", UI_MENU_VOLUME_MUSIC, 0, 100, UI_MENU_VOLUME_MUSIC_DESC, 5, "%.0f %%");
    opt_slider("TOTK_VOLUME_SFX", UI_MENU_VOLUME_SFX, 0, 100, UI_MENU_VOLUME_SFX_DESC, 5, "%.0f %%");
    opt_slider("TOTK_VOLUME_VOICE", UI_MENU_VOLUME_VOICE, 0, 100, UI_MENU_VOLUME_VOICE_DESC, 5, "%.0f %%");
    opt_group(UI_MENU_GRP_CUES);
    opt_toggle("TOTK_MUTE_PICKUP_CHIME", UI_MENU_MUTE_PICKUP_CHIME, UI_MENU_MUTE_PICKUP_CHIME_DESC);
    opt_toggle("TOTK_MUTE_TALK_CUE", UI_MENU_MUTE_TALK_CUE, UI_MENU_MUTE_TALK_CUE_DESC);
    opt_toggle("TOTK_MUTE_ACTION_CUE", UI_MENU_MUTE_ACTION_CUE, UI_MENU_MUTE_ACTION_CUE_DESC);
    opt_toggle("TOTK_MUTE_DIALOGUE_CUE", UI_MENU_MUTE_DIALOGUE_CUE, UI_MENU_MUTE_DIALOGUE_CUE_DESC);
    opt_toggle("TOTK_MUTE_HEART_REFILL", UI_MENU_MUTE_HEART_REFILL, UI_MENU_MUTE_HEART_REFILL_DESC);
    opt_toggle("TOTK_MUTE_HEART_LOSS", UI_MENU_MUTE_HEART_LOSS, UI_MENU_MUTE_HEART_LOSS_DESC);
    opt_end();
}

// A confirmation is open (restart, reset, quit, a binding capture): B and Esc close it, not the menu; L / R stay on the
// page. layout_dock takes it from ImGui's popup stack at the start of each frame, so every popup counts alike.
static bool g_modal;

// The note under the layout: Automatic with a gamepad connected, the layout it picked ("in use: Xbox"). NULL otherwise.
static const char *pad_layout_note(void) {
    int got = input_pad_layout();
    if (got < 0 || strcmp(cfg_value("TOTK_PAD_LAYOUT"), "auto")) return nullptr;
    static char note[96];
    snprintf(note, sizeof note, menu_text(UI_MENU_PAD_LAYOUT_IN_USE),
             menu_text(got == PAD_LAYOUT_XBOX ? UI_MENU_PAD_LAYOUT_XBOX : UI_MENU_PAD_LAYOUT_NINTENDO));
    return note;
}

// The action a key presses, or -1: the walk key is a key of its own, but Shift is B in the default bindings, and a
// walk key that also presses something walks and does that something at the same time. The bindings come from a
// snapshot, and every key of an action is looked at: binds_refresh rebuilds the live table on the polling thread while
// the menu draws, and an action may hold more than the two keys its cells show.
static int key_action(const InputMap *m, int key) {
    for (int a = 0; a < ACTION_COUNT; a++) {
        uint8_t keys[INPUT_BINDING_MAX];
        int n = input_map_keys_of(m, a, keys, INPUT_BINDING_MAX);
        for (int i = 0; i < n; i++)
            if (keys[i] == key) return a;
    }
    return -1;
}

// "also <action>" when another port hotkey or Switch binding also uses the key the setting names, else NULL; note holds
// the text.
// Online chat's keys and combos where online co-op is not offered: they do nothing, so nothing clashes with them
static bool setting_hidden(const char *setting) { return !strncmp(setting, "TOTK_COOP_", 10) && !cfg_online(); }

static const char *key_taken(const char *setting, char *note, size_t size) {
    const char *cur = cfg_value(setting);
    int key = !*cur || !strcasecmp(cur, "none") ? KEY_NONE : input_key_id(cur);
    if (key == KEY_NONE) return nullptr;
    static const struct { const char *setting; UiTextId label; } kHotkeys[] = {
        {"TOTK_SCREENSHOT_KEY", UI_MENU_SCREENSHOT_KEY},
        {"TOTK_FREECAM_KEY", UI_MENU_FREECAM_KEY},
        {"TOTK_FREECAM_EXIT_KEY", UI_MENU_FREECAM_EXIT_KEY},
        {"TOTK_FREECAM_WARP_KEY", UI_MENU_FREECAM_WARP_KEY},
        {"TOTK_FREECAM_SLOW_KEY", UI_MENU_FREECAM_SLOW_KEY},
        {"TOTK_FREECAM_BACK_KEY", UI_MENU_FREECAM_BACK_KEY},
        {"TOTK_FREECAM_UNDO_KEY", UI_MENU_FREECAM_UNDO_KEY},
        {"TOTK_FREECAM_PATH_ADD_KEY", UI_MENU_FREECAM_PATH_ADD_KEY},
        {"TOTK_FREECAM_PATH_PLAY_KEY", UI_MENU_FREECAM_PATH_PLAY_KEY},
        {"TOTK_FREECAM_VIEW_NEXT_KEY", UI_MENU_FREECAM_VIEW_NEXT_KEY},
        {"TOTK_FREECAM_VIEW_SAVE_KEY", UI_MENU_FREECAM_VIEW_SAVE_KEY},
        {"TOTK_FREECAM_LOCK_KEY", UI_MENU_FREECAM_LOCK_KEY},
        {"TOTK_FREECAM_FLIGHT_REC_KEY", UI_MENU_FREECAM_FLIGHT_REC_KEY},
        {"TOTK_FREECAM_FLIGHT_PLAY_KEY", UI_MENU_FREECAM_FLIGHT_PLAY_KEY},
        {"TOTK_COLOR_BYPASS_KEY", UI_MENU_CG_BYPASS_KEY},
        {"TOTK_EFFECTS_BYPASS_KEY", UI_MENU_FX_BYPASS_KEY},
        {"TOTK_QUICKSAVE_KEY", UI_MENU_QUICKSAVE_KEY},
        {"TOTK_QUICKLOAD_KEY", UI_MENU_QUICKLOAD_KEY},
        {"TOTK_CURSOR_KEY", UI_MENU_CURSOR_KEY},
        {"TOTK_WALK_KEY", UI_MENU_WALK_KEY},
        {"TOTK_HUD_TOGGLE_KEY", UI_MENU_HUD_TOGGLE_KEY},
        {"TOTK_FIRST_PERSON_KEY", UI_MENU_FIRST_PERSON_KEY},
        {"TOTK_RAGDOLL_KEY", UI_MENU_RAGDOLL_KEY},
        {"TOTK_COOP_CHAT_KEY", UI_MENU_COOP_CHAT_KEY},
        {"TOTK_COOP_LOCAL_KEY", UI_MENU_COOP_LOCAL_KEY},
        {"TOTK_COOP_PRIVATE_KEY", UI_MENU_COOP_PRIVATE_KEY},
        {"TOTK_COOP_TEAM_KEY", UI_MENU_COOP_TEAM_KEY},
        {"TOTK_HOOD_KEY", UI_MENU_HOOD_KEY},
        {"TOTK_PAUSE_KEY", UI_MENU_PAUSE_KEY},
        {"TOTK_ANIM_KEY", UI_MENU_ANIM_KEY},
        {"TOTK_ZGW_POSE_KEY", UI_MENU_ZGW_POSE_KEY},
        {"TOTK_DOF_MEASURE_KEY", UI_MENU_DOF_MEASURE_KEY},
        {"TOTK_GLOSS_PICK_KEY", UI_MENU_GLOSS_PICK_KEY},
        {"TOTK_WORLD_LIGHT_KEY", UI_MENU_WLIGHT_KEY},
        {"TOTK_EMITTER_KEY", UI_MENU_EMITTER_KEY},
        {"TOTK_ARMOR_NEXT_KEY", UI_MENU_ARMOR_NEXT_KEY},
        {"TOTK_ARMOR_BACK_KEY", UI_MENU_ARMOR_BACK_KEY},
        {"TOTK_SPAWN_AGAIN_KEY", UI_MENU_SPAWN_AGAIN_KEY},
    };
    for (const auto &hk : kHotkeys) {
        if (!strcmp(hk.setting, setting) || setting_hidden(hk.setting)) continue;
        const char *other = cfg_value(hk.setting);
        int ok = !*other || !strcasecmp(other, "none") ? KEY_NONE : input_key_id(other);
        if (ok == key) {
            snprintf(note, size, menu_text(UI_MENU_WALK_KEY_TAKEN), menu_text(hk.label));
            return note;
        }
    }
    InputMap m;
    input_map_snapshot(&m);
    int a = key_action(&m, key);
    if (a < 0 || !input_action_name(a)) return nullptr;
    snprintf(note, size, menu_text(UI_MENU_WALK_KEY_TAKEN), input_action_name(a));
    return note;
}

// 1 when another port hotkey of key_taken's list names the same key as setting (a Switch binding does not count).
static int port_key_taken(const char *setting) {
    static const char *const kHotkeys[] = {
        "TOTK_SCREENSHOT_KEY", "TOTK_FREECAM_KEY", "TOTK_FREECAM_EXIT_KEY", "TOTK_FREECAM_WARP_KEY", "TOTK_COLOR_BYPASS_KEY", "TOTK_QUICKSAVE_KEY",
        "TOTK_FREECAM_SLOW_KEY", "TOTK_FREECAM_BACK_KEY", "TOTK_FREECAM_UNDO_KEY", "TOTK_FREECAM_PATH_ADD_KEY",
        "TOTK_FREECAM_PATH_PLAY_KEY", "TOTK_FREECAM_VIEW_NEXT_KEY", "TOTK_FREECAM_VIEW_SAVE_KEY",
        "TOTK_FREECAM_LOCK_KEY", "TOTK_FREECAM_FLIGHT_REC_KEY", "TOTK_FREECAM_FLIGHT_PLAY_KEY",
        "TOTK_QUICKLOAD_KEY", "TOTK_CURSOR_KEY", "TOTK_WALK_KEY", "TOTK_HUD_TOGGLE_KEY", "TOTK_DOF_MEASURE_KEY",
        "TOTK_WORLD_LIGHT_KEY", "TOTK_ARMOR_NEXT_KEY", "TOTK_ARMOR_BACK_KEY", "TOTK_FIRST_PERSON_KEY",
        "TOTK_RAGDOLL_KEY", "TOTK_HOOD_KEY", "TOTK_PAUSE_KEY", "TOTK_EFFECTS_BYPASS_KEY",
        "TOTK_EMITTER_KEY", "TOTK_ANIM_KEY", "TOTK_ZGW_POSE_KEY",
        "TOTK_COOP_CHAT_KEY", "TOTK_COOP_LOCAL_KEY", "TOTK_COOP_PRIVATE_KEY",
        "TOTK_COOP_TEAM_KEY",
        "TOTK_SPAWN_AGAIN_KEY", "TOTK_GLOSS_PICK_KEY",
    };
    const char *cur = cfg_value(setting);
    int key = !*cur || !strcasecmp(cur, "none") ? KEY_NONE : input_key_id(cur);
    if (key == KEY_NONE) return 0;
    for (const char *other : kHotkeys) {
        if (!strcmp(other, setting) || setting_hidden(other)) continue;
        const char *v = cfg_value(other);
        if ((!*v || !strcasecmp(v, "none") ? KEY_NONE : input_key_id(v)) == key) return 1;
    }
    return 0;
}

// Parse a gamepad combo string without logging (for conflict detection and summary formatting).
static uint32_t parse_pad_mask_quiet(const char *s) {
    if (!s || !*s || !strcasecmp(s, "none")) return 0;
    uint32_t mask = 0;
    char name[32];
    size_t n = 0;
    for (const char *c = s;; c++) {
        if (*c && *c != '+' && *c != ' ') {
            if (n < sizeof name - 1) name[n++] = *c;
            continue;
        }
        if (n) {
            name[n] = 0;
            int p = !strcasecmp(name, "guide") || !strcasecmp(name, "home") ? PAD_GUIDE : input_pad_id(name);
            if (p == PAD_NONE) return 0;
            mask |= 1u << p;
            n = 0;
        }
        if (!*c) break;
    }
    return mask;
}

// "also <hotkey>" when another port hotkey uses the same gamepad combo, else NULL.
static const char *pad_taken(const char *setting, char *note, size_t size) {
    uint32_t mask = parse_pad_mask_quiet(cfg_value(setting));
    if (!mask) return nullptr;
    static const struct { const char *setting; UiTextId label; } kPadHotkeys[] = {
        {"TOTK_SCREENSHOT_PAD", UI_MENU_SCREENSHOT_PAD},
        {"TOTK_FREECAM_PAD", UI_MENU_FREECAM_PAD},
        {"TOTK_FREECAM_EXIT_PAD", UI_MENU_FREECAM_EXIT_PAD},
        {"TOTK_FREECAM_WARP_PAD", UI_MENU_FREECAM_WARP_PAD},
        {"TOTK_FREECAM_SLOW_PAD", UI_MENU_FREECAM_SLOW_PAD},
        {"TOTK_FREECAM_BACK_PAD", UI_MENU_FREECAM_BACK_PAD},
        {"TOTK_FREECAM_UNDO_PAD", UI_MENU_FREECAM_UNDO_PAD},
        {"TOTK_FREECAM_PATH_ADD_PAD", UI_MENU_FREECAM_PATH_ADD_PAD},
        {"TOTK_FREECAM_PATH_PLAY_PAD", UI_MENU_FREECAM_PATH_PLAY_PAD},
        {"TOTK_FREECAM_VIEW_NEXT_PAD", UI_MENU_FREECAM_VIEW_NEXT_PAD},
        {"TOTK_FREECAM_VIEW_SAVE_PAD", UI_MENU_FREECAM_VIEW_SAVE_PAD},
        {"TOTK_FREECAM_LOCK_PAD", UI_MENU_FREECAM_LOCK_PAD},
        {"TOTK_FREECAM_FLIGHT_REC_PAD", UI_MENU_FREECAM_FLIGHT_REC_PAD},
        {"TOTK_FREECAM_FLIGHT_PLAY_PAD", UI_MENU_FREECAM_FLIGHT_PLAY_PAD},
        {"TOTK_COLOR_BYPASS_PAD", UI_MENU_CG_BYPASS_PAD},
        {"TOTK_EFFECTS_BYPASS_PAD", UI_MENU_FX_BYPASS_PAD},
        {"TOTK_HUD_TOGGLE_PAD", UI_MENU_HUD_TOGGLE_PAD},
        {"TOTK_FIRST_PERSON_PAD", UI_MENU_FIRST_PERSON_PAD},
        {"TOTK_RAGDOLL_PAD", UI_MENU_RAGDOLL_PAD},
        {"TOTK_COOP_QUICK_PAD", UI_MENU_COOP_QUICK_PAD},
        {"TOTK_COOP_LOCAL_PAD", UI_MENU_COOP_LOCAL_PAD},
        {"TOTK_COOP_PRIVATE_PAD", UI_MENU_COOP_PRIVATE_PAD},
        {"TOTK_COOP_TEAM_PAD", UI_MENU_COOP_TEAM_PAD},
        {"TOTK_HOOD_PAD", UI_MENU_HOOD_PAD},
        {"TOTK_PAUSE_PAD", UI_MENU_PAUSE_PAD},
        {"TOTK_ANIM_PAD", UI_MENU_ANIM_PAD},
        {"TOTK_ZGW_POSE_PAD", UI_MENU_ZGW_POSE_PAD},
        {"TOTK_DOF_MEASURE_PAD", UI_MENU_DOF_MEASURE_PAD},
        {"TOTK_GLOSS_PICK_PAD", UI_MENU_GLOSS_PICK_PAD},
        {"TOTK_WORLD_LIGHT_PAD", UI_MENU_WLIGHT_PAD},
        {"TOTK_EMITTER_PAD", UI_MENU_EMITTER_PAD},
        {"TOTK_ARMOR_NEXT_PAD", UI_MENU_ARMOR_NEXT_PAD},
        {"TOTK_ARMOR_BACK_PAD", UI_MENU_ARMOR_BACK_PAD},
        {"TOTK_SPAWN_AGAIN_PAD", UI_MENU_SPAWN_AGAIN_PAD},
    };
    for (const auto &hk : kPadHotkeys) {
        if (!strcmp(hk.setting, setting) || setting_hidden(hk.setting)) continue;
        if (parse_pad_mask_quiet(cfg_value(hk.setting)) == mask) {
            snprintf(note, size, menu_text(UI_MENU_WALK_KEY_TAKEN), menu_text(hk.label));
            return note;
        }
    }
    return nullptr;
}

// Format a gamepad combo string (e.g. "capture", "zl+zr+lstick", "guide") using the active pad's button labels.
static void format_pad_combo(const char *s, char *out, size_t cap) {
    if (!cap) return;
    out[0] = 0;
    if (!s || !*s || !strcasecmp(s, "none")) return;
    size_t len = 0;
    char name[32];
    size_t n = 0;
    for (const char *c = s;; c++) {
        if (*c && *c != '+' && *c != ' ') {
            if (n < sizeof name - 1) name[n++] = *c;
            continue;
        }
        if (n) {
            name[n] = 0;
            int p = !strcasecmp(name, "guide") || !strcasecmp(name, "home") ? PAD_GUIDE : input_pad_id(name);
            const char *lbl = p != PAD_NONE ? binds_pad_label(p) : name;
            if (len < cap) {
                int w = snprintf(out + len, cap - len, "%s%s", len ? " + " : "", lbl);
                if (w < 0 || (size_t)w >= cap - len) { len = cap - 1; break; }
                len += (size_t)w;
            }
            n = 0;
        }
        if (!*c) break;
    }
}

// Compact live summary for jump rows on Color / Free camera tabs ("Capture button / F2", "Off", etc.).
static void hotkey_summary(const char *pad_setting, const char *key_setting, char *out, size_t cap) {
    char pbuf[80] = "", kbuf[32] = "";
    if (pad_setting) format_pad_combo(cfg_value(pad_setting), pbuf, sizeof pbuf);
    if (key_setting) {
        const char *k = cfg_value(key_setting);
        if (k && *k && strcasecmp(k, "none")) {
            snprintf(kbuf, sizeof kbuf, "%s", k);
            for (char *p = kbuf; *p; p++)
                if (*p >= 'a' && *p <= 'z') *p = (char)(*p - 'a' + 'A');
        }
    }
    if (pbuf[0] && kbuf[0]) snprintf(out, cap, "%s / %s", pbuf, kbuf);
    else if (pbuf[0]) snprintf(out, cap, "%s", pbuf);
    else if (kbuf[0]) snprintf(out, cap, "%s", kbuf);
    else snprintf(out, cap, "%s", menu_text(UI_MENU_OFF));
}

// The walk key as the handful of keys a player is likely to pick. "none" rather than an empty value closes it: an
// unset key falls back to the default in the settings table, the same as a fresh installation. totk.ini takes any name
// input_map.c knows (walks of the keyboard sticks, not of the gamepad). A key the current bindings also use says which
// action it presses.
static void row_walk_key(void) {
    static const char *const keys[] = {"none", "lshift", "lalt", "lctrl", "tab", "capslock"};
    const char *names[sizeof keys / sizeof *keys] = {menu_text(UI_MENU_OFF), "Shift", "Alt", "Ctrl", "Tab", "Caps Lock"};
    static char note[64];
    opt_choice_list("TOTK_WALK_KEY", UI_MENU_WALK_KEY, keys, names, sizeof keys / sizeof *keys, UI_MENU_WALK_KEY_DESC,
                    -1, key_taken("TOTK_WALK_KEY", note, sizeof note));
}

// The cursor key (input.c input_cursor_key, input_win.c and input_sdl.c): F9 by default, any key or mouse button,
// taken by the bindings' capture window (binds_key_row); Delete leaves it without a key. While it is set it presses no
// binding: it frees the cursor without opening the menu and captures it again.
static void row_cursor_key(void) {
    static char note[64];
    binds_key_row("TOTK_CURSOR_KEY", UI_MENU_CURSOR_KEY, UI_MENU_CURSOR_KEY_DESC,
                  key_taken("TOTK_CURSOR_KEY", note, sizeof note));
}

static void row_quicksave_key(void) {
    static char note[64];
    binds_key_row("TOTK_QUICKSAVE_KEY", UI_MENU_QUICKSAVE_KEY, UI_MENU_QUICKSAVE_KEY_DESC,
                  key_taken("TOTK_QUICKSAVE_KEY", note, sizeof note));
}

static void row_quickload_key(void) {
    static char note[64];
    binds_key_row("TOTK_QUICKLOAD_KEY", UI_MENU_QUICKLOAD_KEY, UI_MENU_QUICKSAVE_KEY_DESC,
                  key_taken("TOTK_QUICKLOAD_KEY", note, sizeof note));
}

static void row_screenshot_key(void) {
    static char note[64];
    binds_key_row("TOTK_SCREENSHOT_KEY", UI_MENU_SCREENSHOT_KEY, UI_MENU_SCREENSHOT_KEY_DESC,
                  key_taken("TOTK_SCREENSHOT_KEY", note, sizeof note));
}

static void row_freecam_key(void) {
    int supported = rt_game_version == 121 || rt_game_version == 143;
    UiTextId why = !supported ? UI_MENU_FREECAM_PAD_V143 : UI_MENU_FREECAM_OFF_NOTE;
    static char note[64];
    binds_key_row("TOTK_FREECAM_KEY", UI_MENU_FREECAM_KEY, UI_MENU_FREECAM_KEY_DESC,
                  freecam_available() ? key_taken("TOTK_FREECAM_KEY", note, sizeof note)
                                      : menu_text(why));
}

// The teleport key acts only while the free camera flies, where the game gets no keys: its Switch binding (T is Y in
// play) is no clash, so only another port hotkey on the same key is noted.
static void row_freecam_warp_key(void) {
    int supported = rt_game_version == 121 || rt_game_version == 143;
    UiTextId why = !supported ? UI_MENU_FREECAM_PAD_V143 : UI_MENU_FREECAM_OFF_NOTE;
    static char note[64];
    const char *taken = nullptr;
    if (freecam_available()) {
        taken = key_taken("TOTK_FREECAM_WARP_KEY", note, sizeof note);
        if (taken && !port_key_taken("TOTK_FREECAM_WARP_KEY")) taken = nullptr;
    }
    binds_key_row("TOTK_FREECAM_WARP_KEY", UI_MENU_FREECAM_WARP_KEY, UI_MENU_FREECAM_WARP_KEY_DESC,
                  freecam_available() ? taken : menu_text(why));
}

// The slow button and key, held while the free camera flies. As with the teleport key, a Switch binding on the same key
// is no clash (Left Shift is B in play), so only another port hotkey is noted.
static void rows_freecam_slow(void) {
    int supported = rt_game_version == 121 || rt_game_version == 143, on = freecam_available();
    UiTextId why = !supported ? UI_MENU_FREECAM_PAD_V143 : UI_MENU_FREECAM_OFF_NOTE;
    static const char *const buttons[] = {"lstick", "rstick", "none"};
    static char note[64], pad_note[64];
    const char *names[3] = {binds_pad_label(PAD_LSTICK), binds_pad_label(PAD_RSTICK), menu_text(UI_MENU_OFF)};
    if (!on) opt_disable_next(why);
    opt_choice_list("TOTK_FREECAM_SLOW_PAD", UI_MENU_FREECAM_SLOW_PAD, buttons, names, 3, UI_MENU_FREECAM_SLOW_PAD_DESC,
                    -1, on ? pad_taken("TOTK_FREECAM_SLOW_PAD", pad_note, sizeof pad_note) : nullptr);
    const char *taken = nullptr;
    if (on && port_key_taken("TOTK_FREECAM_SLOW_KEY")) taken = key_taken("TOTK_FREECAM_SLOW_KEY", note, sizeof note);
    binds_key_row("TOTK_FREECAM_SLOW_KEY", UI_MENU_FREECAM_SLOW_KEY, UI_MENU_FREECAM_SLOW_KEY_DESC,
                  on ? taken : menu_text(why));
}

// The flying camera's other hotkeys (input.c freecam_hotkeys_gate), a combo and a key each.
struct FcCombos {
    const char *values[3], *names[3];
    char shown[2][128], note[64], key_note[64];
};

static const char *const *fc_combo_names(FcCombos &c) {
    for (int i = 0; i < 2; i++) format_pad_combo(c.values[i], c.shown[i], sizeof c.shown[i]), c.names[i] = c.shown[i];
    c.names[2] = menu_text(UI_MENU_OFF);
    return c.names;
}

// In flight the game gets no keys, so only another port hotkey on the key is a clash; in_play: the key works in play
// too, where a Switch binding on it clashes as well.
static const char *fc_key_taken(const char *setting, char (&note)[64], bool in_play = false) {
    return in_play || port_key_taken(setting) ? key_taken(setting, note, sizeof note) : nullptr;
}

static void rows_freecam_hotkeys(void) {
    int supported = rt_game_version == 121 || rt_game_version == 143, on = freecam_available();
    UiTextId why = !supported ? UI_MENU_FREECAM_PAD_V143 : UI_MENU_FREECAM_OFF_NOTE;
    if (!on) opt_disable_next(why);
    // Single buttons too: this one also works on a locked view, where the game keeps every button it uses, so of the
    // game's own only the stick's click is offered
    static const char *const leaves[] = {"guide", "capture", "rstick", "lstick+rstick", "zl+zr+back", "l+r+back", "none"};
    enum { LEAVES = sizeof leaves / sizeof *leaves };
    static char leave_shown[LEAVES - 1][128], leave_note[64], leave_key_note[64];
    const char *leave_names[LEAVES];
    for (int i = 0; i < LEAVES - 1; i++)
        format_pad_combo(leaves[i], leave_shown[i], sizeof leave_shown[i]), leave_names[i] = leave_shown[i];
    leave_names[LEAVES - 1] = menu_text(UI_MENU_OFF);
    opt_choice_list("TOTK_FREECAM_EXIT_PAD", UI_MENU_FREECAM_EXIT_PAD, leaves, leave_names, LEAVES,
                    UI_MENU_FREECAM_EXIT_PAD_DESC, -1, on ? pad_taken("TOTK_FREECAM_EXIT_PAD", leave_note, sizeof leave_note) : nullptr);
    binds_key_row("TOTK_FREECAM_EXIT_KEY", UI_MENU_FREECAM_EXIT_KEY, UI_MENU_FREECAM_EXIT_KEY_DESC,
                  on ? fc_key_taken("TOTK_FREECAM_EXIT_KEY", leave_key_note, true) : menu_text(why));
    if (!on) opt_disable_next(why);
    static FcCombos back = {{"zl+zr+west", "l+r+west", "none"}};
    opt_choice_list("TOTK_FREECAM_BACK_PAD", UI_MENU_FREECAM_BACK_PAD, back.values, fc_combo_names(back), 3,
                    UI_MENU_FREECAM_BACK_PAD_DESC, -1, on ? pad_taken("TOTK_FREECAM_BACK_PAD", back.note, sizeof back.note) : nullptr);
    binds_key_row("TOTK_FREECAM_BACK_KEY", UI_MENU_FREECAM_BACK_KEY, UI_MENU_FREECAM_BACK_KEY_DESC,
                  on ? fc_key_taken("TOTK_FREECAM_BACK_KEY", back.key_note) : menu_text(why));
    if (!on) opt_disable_next(why);
    static FcCombos undo = {{"zl+zr+east", "l+r+east", "none"}};
    opt_choice_list("TOTK_FREECAM_UNDO_PAD", UI_MENU_FREECAM_UNDO_PAD, undo.values, fc_combo_names(undo), 3,
                    UI_MENU_FREECAM_UNDO_PAD_DESC, -1, on ? pad_taken("TOTK_FREECAM_UNDO_PAD", undo.note, sizeof undo.note) : nullptr);
    binds_key_row("TOTK_FREECAM_UNDO_KEY", UI_MENU_FREECAM_UNDO_KEY, UI_MENU_FREECAM_UNDO_KEY_DESC,
                  on ? fc_key_taken("TOTK_FREECAM_UNDO_KEY", undo.key_note, true) : menu_text(why));
    if (!on) opt_disable_next(why);
    static FcCombos path_add = {{"zl+zr+dpad_up", "l+r+dpad_up", "none"}};
    opt_choice_list("TOTK_FREECAM_PATH_ADD_PAD", UI_MENU_FREECAM_PATH_ADD_PAD, path_add.values, fc_combo_names(path_add), 3,
                    UI_MENU_FREECAM_PATH_ADD_PAD_DESC, -1, on ? pad_taken("TOTK_FREECAM_PATH_ADD_PAD", path_add.note, sizeof path_add.note) : nullptr);
    binds_key_row("TOTK_FREECAM_PATH_ADD_KEY", UI_MENU_FREECAM_PATH_ADD_KEY, UI_MENU_FREECAM_PATH_ADD_KEY_DESC,
                  on ? fc_key_taken("TOTK_FREECAM_PATH_ADD_KEY", path_add.key_note) : menu_text(why));
    if (!on) opt_disable_next(why);
    static FcCombos path_play = {{"zl+zr+north", "l+r+north", "none"}};
    opt_choice_list("TOTK_FREECAM_PATH_PLAY_PAD", UI_MENU_FREECAM_PATH_PLAY_PAD, path_play.values, fc_combo_names(path_play), 3,
                    UI_MENU_FREECAM_PATH_PLAY_PAD_DESC, -1, on ? pad_taken("TOTK_FREECAM_PATH_PLAY_PAD", path_play.note, sizeof path_play.note) : nullptr);
    binds_key_row("TOTK_FREECAM_PATH_PLAY_KEY", UI_MENU_FREECAM_PATH_PLAY_KEY, UI_MENU_FREECAM_PATH_PLAY_KEY_DESC,
                  on ? fc_key_taken("TOTK_FREECAM_PATH_PLAY_KEY", path_play.key_note) : menu_text(why));
    if (!on) opt_disable_next(why);
    static FcCombos view_next = {{"zl+zr+dpad_right", "l+r+dpad_right", "none"}};
    opt_choice_list("TOTK_FREECAM_VIEW_NEXT_PAD", UI_MENU_FREECAM_VIEW_NEXT_PAD, view_next.values, fc_combo_names(view_next), 3,
                    UI_MENU_FREECAM_VIEW_NEXT_PAD_DESC, -1, on ? pad_taken("TOTK_FREECAM_VIEW_NEXT_PAD", view_next.note, sizeof view_next.note) : nullptr);
    binds_key_row("TOTK_FREECAM_VIEW_NEXT_KEY", UI_MENU_FREECAM_VIEW_NEXT_KEY, UI_MENU_FREECAM_VIEW_NEXT_KEY_DESC,
                  on ? fc_key_taken("TOTK_FREECAM_VIEW_NEXT_KEY", view_next.key_note) : menu_text(why));
    if (!on) opt_disable_next(why);
    static FcCombos view_save = {{"zl+zr+dpad_down", "l+r+dpad_down", "none"}};
    opt_choice_list("TOTK_FREECAM_VIEW_SAVE_PAD", UI_MENU_FREECAM_VIEW_SAVE_PAD, view_save.values, fc_combo_names(view_save), 3,
                    UI_MENU_FREECAM_VIEW_SAVE_PAD_DESC, -1, on ? pad_taken("TOTK_FREECAM_VIEW_SAVE_PAD", view_save.note, sizeof view_save.note) : nullptr);
    binds_key_row("TOTK_FREECAM_VIEW_SAVE_KEY", UI_MENU_FREECAM_VIEW_SAVE_KEY, UI_MENU_FREECAM_VIEW_SAVE_KEY_DESC,
                  on ? fc_key_taken("TOTK_FREECAM_VIEW_SAVE_KEY", view_save.key_note) : menu_text(why));
    if (!on) opt_disable_next(why);
    static FcCombos lock = {{"zl+zr+dpad_left", "l+r+dpad_left", "none"}};
    opt_choice_list("TOTK_FREECAM_LOCK_PAD", UI_MENU_FREECAM_LOCK_PAD, lock.values, fc_combo_names(lock), 3,
                    UI_MENU_FREECAM_LOCK_PAD_DESC, -1, on ? pad_taken("TOTK_FREECAM_LOCK_PAD", lock.note, sizeof lock.note) : nullptr);
    binds_key_row("TOTK_FREECAM_LOCK_KEY", UI_MENU_FREECAM_LOCK_KEY, UI_MENU_FREECAM_LOCK_KEY_DESC,
                  on ? fc_key_taken("TOTK_FREECAM_LOCK_KEY", lock.key_note) : menu_text(why));
    if (!on) opt_disable_next(why);
    static FcCombos flight_rec = {{"zl+zr+rstick", "l+r+rstick", "none"}};
    opt_choice_list("TOTK_FREECAM_FLIGHT_REC_PAD", UI_MENU_FREECAM_FLIGHT_REC_PAD, flight_rec.values, fc_combo_names(flight_rec), 3,
                    UI_MENU_FREECAM_FLIGHT_REC_PAD_DESC, -1, on ? pad_taken("TOTK_FREECAM_FLIGHT_REC_PAD", flight_rec.note, sizeof flight_rec.note) : nullptr);
    binds_key_row("TOTK_FREECAM_FLIGHT_REC_KEY", UI_MENU_FREECAM_FLIGHT_REC_KEY, UI_MENU_FREECAM_FLIGHT_REC_KEY_DESC,
                  on ? fc_key_taken("TOTK_FREECAM_FLIGHT_REC_KEY", flight_rec.key_note) : menu_text(why));
    if (!on) opt_disable_next(why);
    static FcCombos flight_play = {{"zl+zr+lstick", "l+r+lstick", "none"}};
    opt_choice_list("TOTK_FREECAM_FLIGHT_PLAY_PAD", UI_MENU_FREECAM_FLIGHT_PLAY_PAD, flight_play.values, fc_combo_names(flight_play), 3,
                    UI_MENU_FREECAM_FLIGHT_PLAY_PAD_DESC, -1, on ? pad_taken("TOTK_FREECAM_FLIGHT_PLAY_PAD", flight_play.note, sizeof flight_play.note) : nullptr);
    binds_key_row("TOTK_FREECAM_FLIGHT_PLAY_KEY", UI_MENU_FREECAM_FLIGHT_PLAY_KEY, UI_MENU_FREECAM_FLIGHT_PLAY_KEY_DESC,
                  on ? fc_key_taken("TOTK_FREECAM_FLIGHT_PLAY_KEY", flight_play.key_note) : menu_text(why));
}

static void row_effects_bypass_key(void) {
    static char note[64];
    binds_key_row("TOTK_EFFECTS_BYPASS_KEY", UI_MENU_FX_BYPASS_KEY, UI_MENU_FX_BYPASS_KEY_DESC,
                  key_taken("TOTK_EFFECTS_BYPASS_KEY", note, sizeof note));
}

static void row_color_bypass_key(void) {
    static char note[64];
    binds_key_row("TOTK_COLOR_BYPASS_KEY", UI_MENU_CG_BYPASS_KEY, UI_MENU_CG_BYPASS_KEY_DESC,
                  key_taken("TOTK_COLOR_BYPASS_KEY", note, sizeof note));
}

static void row_dof_measure_key(void) {
    static char note[64];
    binds_key_row("TOTK_DOF_MEASURE_KEY", UI_MENU_DOF_MEASURE_KEY, UI_MENU_DOF_MEASURE_KEY_DESC,
                  key_taken("TOTK_DOF_MEASURE_KEY", note, sizeof note));
}

static void row_gloss_pick_key(void) {
    static char note[64];
    binds_key_row("TOTK_GLOSS_PICK_KEY", UI_MENU_GLOSS_PICK_KEY, UI_MENU_GLOSS_PICK_KEY_DESC,
                  key_taken("TOTK_GLOSS_PICK_KEY", note, sizeof note));
}

static void row_world_light_key(void) {
    static char note[64];
    binds_key_row("TOTK_WORLD_LIGHT_KEY", UI_MENU_WLIGHT_KEY, UI_MENU_WLIGHT_KEY_DESC,
                  key_taken("TOTK_WORLD_LIGHT_KEY", note, sizeof note));
}

static void row_emitter_key(void) {
    static char note[64];
    binds_key_row("TOTK_EMITTER_KEY", UI_MENU_EMITTER_KEY, UI_MENU_EMITTER_KEY_DESC,
                  key_taken("TOTK_EMITTER_KEY", note, sizeof note));
}

// The armor sets' keys and combos (armor_sets.c), shown while the feature can run on this build
static void rows_armor_keys(void) {
    if (rt_patch_set("armor_sets") < 0) return;
    static char note[2][64], lr[2][128], zlzr[2][128], pad_note[2][64];
    static const char *const next_combos[] = {"none", "l+r+dpad_right", "zl+zr+dpad_right"};
    static const char *const back_combos[] = {"none", "l+r+rstick", "zl+zr+rstick"};
    const char *names[2][3];
    for (int k = 0; k < 2; k++) {
        const int last = k ? PAD_RSTICK : PAD_DPAD_RIGHT;
        snprintf(lr[k], sizeof lr[k], "%s + %s + %s", binds_pad_label(PAD_L), binds_pad_label(PAD_R), binds_pad_label(last));
        snprintf(zlzr[k], sizeof zlzr[k], "%s + %s + %s", binds_pad_label(PAD_ZL), binds_pad_label(PAD_ZR),
                 binds_pad_label(last));
        names[k][0] = menu_text(UI_MENU_OFF), names[k][1] = lr[k], names[k][2] = zlzr[k];
    }
    // The rows are written out with their keys and labels in the call, not in the loop above, so tools/menu_map.py
    // finds them for docs/settings-menu
    opt_choice_list("TOTK_ARMOR_NEXT_PAD", UI_MENU_ARMOR_NEXT_PAD, next_combos, names[0], 3, UI_MENU_ARMOR_NEXT_PAD_DESC,
                    -1, pad_taken("TOTK_ARMOR_NEXT_PAD", pad_note[0], sizeof pad_note[0]));
    binds_key_row("TOTK_ARMOR_NEXT_KEY", UI_MENU_ARMOR_NEXT_KEY, UI_MENU_ARMOR_NEXT_KEY_DESC,
                  key_taken("TOTK_ARMOR_NEXT_KEY", note[0], sizeof note[0]));
    opt_choice_list("TOTK_ARMOR_BACK_PAD", UI_MENU_ARMOR_BACK_PAD, back_combos, names[1], 3, UI_MENU_ARMOR_BACK_PAD_DESC,
                    -1, pad_taken("TOTK_ARMOR_BACK_PAD", pad_note[1], sizeof pad_note[1]));
    binds_key_row("TOTK_ARMOR_BACK_KEY", UI_MENU_ARMOR_BACK_KEY, UI_MENU_ARMOR_BACK_KEY_DESC,
                  key_taken("TOTK_ARMOR_BACK_KEY", note[1], sizeof note[1]));
}

// The first-person camera's key and combo (first_person.c first_person_toggle), shown while this build has it
static void rows_first_person_keys(void) {
    if (!first_person_available()) return;
    static const char *const combos[] = {"none", "l+r+lstick", "zl+zr+lstick"};
    static char lr[128], zlzr[128], pad_note[64], note[64];
    snprintf(lr, sizeof lr, "%s + %s + %s", binds_pad_label(PAD_L), binds_pad_label(PAD_R), binds_pad_label(PAD_LSTICK));
    snprintf(zlzr, sizeof zlzr, "%s + %s + %s", binds_pad_label(PAD_ZL), binds_pad_label(PAD_ZR),
             binds_pad_label(PAD_LSTICK));
    const char *names[3] = {menu_text(UI_MENU_OFF), lr, zlzr};
    opt_choice_list("TOTK_FIRST_PERSON_PAD", UI_MENU_FIRST_PERSON_PAD, combos, names, 3, UI_MENU_FIRST_PERSON_PAD_DESC,
                    -1, pad_taken("TOTK_FIRST_PERSON_PAD", pad_note, sizeof pad_note));
    binds_key_row("TOTK_FIRST_PERSON_KEY", UI_MENU_FIRST_PERSON_KEY, UI_MENU_FIRST_PERSON_KEY_DESC,
                  key_taken("TOTK_FIRST_PERSON_KEY", note, sizeof note));
}

// The ragdoll button's key and combo (ragdoll.c ragdoll_request), shown while this build has it
static void rows_ragdoll_keys(void) {
    if (!ragdoll_available()) return;
    static const char *const combos[] = {"none", "l+r+west", "zl+zr+west"};
    static char lr[128], zlzr[128], pad_note[64], note[64];
    snprintf(lr, sizeof lr, "%s + %s + %s", binds_pad_label(PAD_L), binds_pad_label(PAD_R), binds_pad_label(PAD_WEST));
    snprintf(zlzr, sizeof zlzr, "%s + %s + %s", binds_pad_label(PAD_ZL), binds_pad_label(PAD_ZR), binds_pad_label(PAD_WEST));
    const char *names[3] = {menu_text(UI_MENU_OFF), lr, zlzr};
    opt_choice_list("TOTK_RAGDOLL_PAD", UI_MENU_RAGDOLL_PAD, combos, names, 3, UI_MENU_RAGDOLL_PAD_DESC,
                    -1, pad_taken("TOTK_RAGDOLL_PAD", pad_note, sizeof pad_note));
    binds_key_row("TOTK_RAGDOLL_KEY", UI_MENU_RAGDOLL_KEY, UI_MENU_RAGDOLL_KEY_DESC,
                  key_taken("TOTK_RAGDOLL_KEY", note, sizeof note));
}

// One of online chat's combos: L + R or ZL + ZR with a direction of its own, so that the four can be on together
static void row_chat_pad(const char *setting, UiTextId label, UiTextId desc, const char *way, int pad) {
    char lr[32], zlzr[32], name[2][128], note[64];
    snprintf(lr, sizeof lr, "l+r+%s", way);
    snprintf(zlzr, sizeof zlzr, "zl+zr+%s", way);
    snprintf(name[0], sizeof name[0], "%s + %s + %s", binds_pad_label(PAD_L), binds_pad_label(PAD_R), binds_pad_label(pad));
    snprintf(name[1], sizeof name[1], "%s + %s + %s", binds_pad_label(PAD_ZL), binds_pad_label(PAD_ZR), binds_pad_label(pad));
    const char *const combos[] = {"none", lr, zlzr};
    const char *names[] = {menu_text(UI_MENU_OFF), name[0], name[1]};
    opt_choice_list(setting, label, combos, names, 3, desc, -1, pad_taken(setting, note, sizeof note));
}

// Online chat's keys and combos (coop_chat.c coop_chat_keys), shown where online play exists
static void rows_chat_keys(void) {
    if (!cfg_online()) return;
    static char note[4][64];
    binds_key_row("TOTK_COOP_CHAT_KEY", UI_MENU_COOP_CHAT_KEY, UI_MENU_COOP_CHAT_KEY_DESC,
                  key_taken("TOTK_COOP_CHAT_KEY", note[0], sizeof note[0]));
    binds_key_row("TOTK_COOP_LOCAL_KEY", UI_MENU_COOP_LOCAL_KEY, UI_MENU_COOP_LOCAL_KEY_DESC,
                  key_taken("TOTK_COOP_LOCAL_KEY", note[1], sizeof note[1]));
    binds_key_row("TOTK_COOP_PRIVATE_KEY", UI_MENU_COOP_PRIVATE_KEY, UI_MENU_COOP_PRIVATE_KEY_DESC,
                  key_taken("TOTK_COOP_PRIVATE_KEY", note[2], sizeof note[2]));
    binds_key_row("TOTK_COOP_TEAM_KEY", UI_MENU_COOP_TEAM_KEY, UI_MENU_COOP_TEAM_KEY_DESC,
                  key_taken("TOTK_COOP_TEAM_KEY", note[3], sizeof note[3]));
    row_chat_pad("TOTK_COOP_QUICK_PAD", UI_MENU_COOP_QUICK_PAD, UI_MENU_COOP_QUICK_PAD_DESC, "dpad_up", PAD_DPAD_UP);
    row_chat_pad("TOTK_COOP_LOCAL_PAD", UI_MENU_COOP_LOCAL_PAD, UI_MENU_COOP_LOCAL_KEY_DESC, "dpad_left", PAD_DPAD_LEFT);
    row_chat_pad("TOTK_COOP_PRIVATE_PAD", UI_MENU_COOP_PRIVATE_PAD, UI_MENU_COOP_PRIVATE_KEY_DESC, "dpad_right", PAD_DPAD_RIGHT);
    row_chat_pad("TOTK_COOP_TEAM_PAD", UI_MENU_COOP_TEAM_PAD, UI_MENU_COOP_TEAM_KEY_DESC, "dpad_down", PAD_DPAD_DOWN);
}

// The hood's key and combo (armor_sets.c armor_hood_request), shown while this build has it
static void rows_hood_keys(void) {
    if (!armor_hood_available()) return;
    static const char *const combos[] = {"none", "l+r+east", "zl+zr+east"};
    static char lr[128], zlzr[128], pad_note[64], note[64];
    snprintf(lr, sizeof lr, "%s + %s + %s", binds_pad_label(PAD_L), binds_pad_label(PAD_R), binds_pad_label(PAD_EAST));
    snprintf(zlzr, sizeof zlzr, "%s + %s + %s", binds_pad_label(PAD_ZL), binds_pad_label(PAD_ZR), binds_pad_label(PAD_EAST));
    const char *names[3] = {menu_text(UI_MENU_OFF), lr, zlzr};
    opt_choice_list("TOTK_HOOD_PAD", UI_MENU_HOOD_PAD, combos, names, 3, UI_MENU_HOOD_PAD_DESC,
                    -1, pad_taken("TOTK_HOOD_PAD", pad_note, sizeof pad_note));
    binds_key_row("TOTK_HOOD_KEY", UI_MENU_HOOD_KEY, UI_MENU_HOOD_KEY_DESC,
                  key_taken("TOTK_HOOD_KEY", note, sizeof note));
}

// The pause's key and combo (true_pause.c true_pause_toggle), shown while this build has it
static void rows_pause_keys(void) {
    if (!true_pause_supported()) return;
    static const char *const combos[] = {"none", "zl+back", "l+r+dpad_up"};
    static char zl[128], lr[128], pad_note[64], note[64];
    snprintf(zl, sizeof zl, "%s + %s", binds_pad_label(PAD_ZL), binds_pad_label(PAD_BACK));
    snprintf(lr, sizeof lr, "%s + %s + %s", binds_pad_label(PAD_L), binds_pad_label(PAD_R), binds_pad_label(PAD_DPAD_UP));
    const char *names[3] = {menu_text(UI_MENU_OFF), zl, lr};
    opt_choice_list("TOTK_PAUSE_PAD", UI_MENU_PAUSE_PAD, combos, names, 3, UI_MENU_PAUSE_PAD_DESC,
                    -1, pad_taken("TOTK_PAUSE_PAD", pad_note, sizeof pad_note));
    binds_key_row("TOTK_PAUSE_KEY", UI_MENU_PAUSE_KEY, UI_MENU_PAUSE_KEY_DESC,
                  key_taken("TOTK_PAUSE_KEY", note, sizeof note));
}

// The favorite animation's key and combo (anim_player.c anim_hotkey), shown while this build has it
static void rows_anim_keys(void) {
    if (!anim_available()) return;
    static const char *const combos[] = {"none", "l+r+north", "zl+zr+north"};
    static char lr[128], zlzr[128], pad_note[64], note[64];
    snprintf(lr, sizeof lr, "%s + %s + %s", binds_pad_label(PAD_L), binds_pad_label(PAD_R), binds_pad_label(PAD_NORTH));
    snprintf(zlzr, sizeof zlzr, "%s + %s + %s", binds_pad_label(PAD_ZL), binds_pad_label(PAD_ZR), binds_pad_label(PAD_NORTH));
    const char *names[3] = {menu_text(UI_MENU_OFF), lr, zlzr};
    opt_choice_list("TOTK_ANIM_PAD", UI_MENU_ANIM_PAD, combos, names, 3, UI_MENU_ANIM_PAD_DESC, -1,
                    pad_taken("TOTK_ANIM_PAD", pad_note, sizeof pad_note));
    binds_key_row("TOTK_ANIM_KEY", UI_MENU_ANIM_KEY, UI_MENU_ANIM_KEY_DESC, key_taken("TOTK_ANIM_KEY", note, sizeof note));
}

// The next ZGW pose's key and combo (zgw_play.c zgw_pose_next), shown while ZGW runs
static void rows_zgw_pose_keys(void) {
    if (!zgw_poses_available()) return;
    static const char *const combos[] = {"none", "l+r+west", "zl+zr+west"};
    static char lr[128], zlzr[128], pad_note[64], note[64];
    snprintf(lr, sizeof lr, "%s + %s + %s", binds_pad_label(PAD_L), binds_pad_label(PAD_R), binds_pad_label(PAD_WEST));
    snprintf(zlzr, sizeof zlzr, "%s + %s + %s", binds_pad_label(PAD_ZL), binds_pad_label(PAD_ZR), binds_pad_label(PAD_WEST));
    const char *names[3] = {menu_text(UI_MENU_OFF), lr, zlzr};
    opt_choice_list("TOTK_ZGW_POSE_PAD", UI_MENU_ZGW_POSE_PAD, combos, names, 3, UI_MENU_ZGW_POSE_PAD_DESC, -1,
                    pad_taken("TOTK_ZGW_POSE_PAD", pad_note, sizeof pad_note));
    binds_key_row("TOTK_ZGW_POSE_KEY", UI_MENU_ZGW_POSE_KEY, UI_MENU_ZGW_POSE_KEY_DESC, key_taken("TOTK_ZGW_POSE_KEY", note, sizeof note));
}

static void row_spawn_again_key(void) {
    static char note[64];
    binds_key_row("TOTK_SPAWN_AGAIN_KEY", UI_MENU_SPAWN_AGAIN_KEY, UI_MENU_SPAWN_AGAIN_KEY_DESC,
                  key_taken("TOTK_SPAWN_AGAIN_KEY", note, sizeof note));
}

static void row_hud_toggle_key(void) {
    static char note[64];
    binds_key_row("TOTK_HUD_TOGGLE_KEY", UI_MENU_HUD_TOGGLE_KEY, UI_MENU_HUD_TOGGLE_KEY_DESC,
                  key_taken("TOTK_HUD_TOGGLE_KEY", note, sizeof note));
}

// The note under the prompts. The settings name a folder of prompts (input_prompts_folder: the prompts and the pad
// layout, as a layout that puts A on the right button needs the face buttons named the other way round), but the game
// reads its fonts and UI archive once at start (romfs.c overlay_init). While the folder in use differs: when the
// install lacks the one asked for (folders_tick looked), that it is being made in the background, or that it is
// missing (no setup's tools) or could not be made; else why it was left out at start (damaged, a RomFS mod with the
// same files, which they are being put on for the next start or cannot be, TOTK_ROMFS_PATCHES), else "prompts change after restart", and only then *restart is set: a restart would
// bring the prompts asked for. NULL when they match.
static const char *prompts_note(bool *restart) {
    *restart = false;
    const char *layout = cfg_value("TOTK_PAD_LAYOUT"), *used = romfs_prompts();
    const char *want = input_prompts_folder(input_prompts_pick(cfg_get("TOTK_PROMPTS"), layout), layout);
    if (want == used || (want && used && !strcmp(want, used))) return nullptr;
    // A game resolution of another shape needs a folder of its own for the prompts (<folder>-<w>x<h>, one per shape).
    // The setup writes it for the shapes of the displays it saw and the prompts totk.ini had then; at another shape
    // the shape is the reason, not a damaged install.
    int need = g_folders.missing & (ROMFS_NEED_PROMPTS | ROMFS_NEED_SHAPED_PROMPTS), state = folders_state(need);
    if (state > 0) return menu_text(UI_MENU_PROMPTS_PREPARING);
    if (state < 0) return menu_text(UI_MENU_SHAPE_PREPARE_FAILED);
    if (need & ROMFS_NEED_PROMPTS) return menu_text(UI_MENU_PROMPTS_MISSING);
    if (need) return menu_text(UI_MENU_PROMPTS_OFF_SHAPE);
    // ROMFS_PROMPTS_MISSING and _SHAPE: the folder the start lacked is there now, or the resolution needs another one
    switch (romfs_prompts_off(want)) {
    case ROMFS_PROMPTS_FAILED: return menu_text(UI_MENU_PROMPTS_FAILED);
    case ROMFS_PROMPTS_MODS: return menu_text(UI_MENU_PROMPTS_OFF_MODS);
    case ROMFS_PROMPTS_MODS_MAKING: *restart = true; return menu_text(UI_MENU_PROMPTS_MODS_MAKING);
    case ROMFS_PROMPTS_PATCHES: return menu_text(UI_MENU_PROMPTS_OFF_PATCHES);
    default: *restart = true; return menu_text(UI_MENU_PROMPTS_RESTART);
    }
}

// The confirmation of "Restart now", over the menu; Cancel has the cursor first. The bottom row offers it on every
// tab, the prompts note and the cheats rebuild open it too. Restart writes totk.ini, then closes the game as Quit does
// and starts it again (gfx_window_request_restart). From the General tab's Install now (restart_update) it asks to
// install the staged update instead: the game closes and the setup starts it again (update_install_arm). It waits while the game writes a save, and the game stays when
// totk.ini cannot be written, as a changed setting would not come back. From the Cheats tab (restart_rebuild) Restart
// also lets the next start rebuild for cheats whose last rebuild failed (cheats_rebuild_allow).
static bool restart_rebuild;
static void restart_confirm(void) {
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal("##restart_confirm", nullptr,
                                ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize))
        return;
    ImGui::TextUnformatted(menu_text(restart_update ? UI_MENU_UPDATE_CONFIRM : UI_MENU_RESTART_CONFIRM));
    bool saving = fs_save_busy() != 0;
    if (saving || !cfg_last_save_ok())
        ImGui::TextColored(ImVec4(0.95f, 0.45f, 0.35f, 1), "%s",
                           menu_text(saving ? UI_MENU_RESTART_SAVING : UI_MENU_SAVE_FAILED));
    ImGui::Spacing();
    const char *yes = menu_text(restart_update ? UI_MENU_UPDATE_YES : UI_MENU_RESTART_YES);
    const char *no = menu_text(UI_MENU_RESET_NO);
    const ImGuiStyle &st = ImGui::GetStyle();
    float bw = fmaxf(ImGui::CalcTextSize(yes).x, ImGui::CalcTextSize(no).x) + st.FramePadding.x * 4;
    bool close = ImGui::Button(no, ImVec2(bw, 0));
    if (ImGui::IsWindowAppearing()) ImGui::SetItemDefaultFocus();
    ImGui::SameLine();
    ImGui::BeginDisabled(saving);
    if (ImGui::Button(yes, ImVec2(bw, 0)) && cfg_save()) {
        if (restart_update) {
            if (update_install_arm()) gfx_window_request_close();   // gfx_window_closed starts the install
        } else {
            if (restart_rebuild) cheats_rebuild_allow();
            gfx_window_request_restart();
        }
    }
    ImGui::EndDisabled();
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false))
        close = true;
    if (close) {
        ImGui::CloseCurrentPopup();
        restart_rebuild = false;
        opt_focus_key(restart_update ? "##update_install" : g_asked_from);   // back on the row it came from
        restart_update = false;
    }
    ImGui::EndPopup();
}

// Quick save (quicksave.c, 1.4.3 only) and the keys it listens to, which are set on Keybinds: the row says where.
static void rows_quicksave(void) {
    if (rt_game_version != 143) opt_disable_next(UI_MENU_QUICKSAVE_V143);
    opt_toggle("TOTK_QUICKSAVE", UI_MENU_QUICKSAVE, UI_MENU_QUICKSAVE_DESC);
    char keys[160], save_key[64], load_key[64];
    hotkey_summary(nullptr, "TOTK_QUICKSAVE_KEY", save_key, sizeof save_key);
    hotkey_summary(nullptr, "TOTK_QUICKLOAD_KEY", load_key, sizeof load_key);
    snprintf(keys, sizeof keys, "%s / %s", save_key, load_key);
    if (opt_text_row("##go_quicksave_keys", menu_text(UI_MENU_QUICKSAVE_KEYS), keys, menu_text(UI_MENU_KEYBINDS_NOTE),
                     menu_text(UI_MENU_QUICKSAVE_KEYS_DESC), false) == 2)
        go_to(TAB_KEYBINDS, "QUICKSAVE_KEY#0");   // binds_key_row's first cell
}

static void rows_gameplay_tweaks(void) {
    opt_group(UI_MENU_GROUP_GAMEPLAY_TWEAKS);
    opt_toggle("TOTK_GAMEPLAY_TWEAKS_ENABLED", UI_MENU_GAMEPLAY_TWEAKS_ENABLED, UI_MENU_GAMEPLAY_TWEAKS_ENABLED_DESC);
    if (!cfg_bool("TOTK_GAMEPLAY_TWEAKS_ENABLED")) return;

    opt_toggle("TOTK_GAMEPLAY_ULTRAHAND_ROTATE", UI_MENU_GAMEPLAY_ULTRAHAND_ROTATE, UI_MENU_GAMEPLAY_ULTRAHAND_ROTATE_DESC);
    opt_toggle("TOTK_GAMEPLAY_ULTRAHAND_C_AXIS", UI_MENU_GAMEPLAY_ULTRAHAND_C_AXIS, UI_MENU_GAMEPLAY_ULTRAHAND_C_AXIS_DESC);
    opt_slider("TOTK_GAMEPLAY_ROTATION_SENSITIVITY", UI_MENU_GAMEPLAY_ROTATION_SENSITIVITY, 0.25f, 4.0f,
               UI_MENU_GAMEPLAY_ROTATION_SENSITIVITY_DESC, 0.05f, "%.2fx");
    opt_toggle("TOTK_GAMEPLAY_ULTRAHAND_DISTANCE", UI_MENU_GAMEPLAY_ULTRAHAND_DISTANCE, UI_MENU_GAMEPLAY_ULTRAHAND_DISTANCE_DESC);
    opt_slider("TOTK_GAMEPLAY_DISTANCE_SENSITIVITY", UI_MENU_GAMEPLAY_DISTANCE_SENSITIVITY, 0.25f, 4.0f,
               UI_MENU_GAMEPLAY_DISTANCE_SENSITIVITY_DESC, 0.05f, "%.2fx");

    opt_toggle("TOTK_GAMEPLAY_WEAPON_WHEEL", UI_MENU_GAMEPLAY_WEAPON_WHEEL, UI_MENU_GAMEPLAY_WEAPON_WHEEL_DESC);
    opt_slider("TOTK_GAMEPLAY_WEAPON_SENSITIVITY", UI_MENU_GAMEPLAY_WEAPON_SENSITIVITY, 0.25f, 4.0f,
               UI_MENU_GAMEPLAY_WEAPON_SENSITIVITY_DESC, 0.05f, "%.2fx");
    opt_toggle("TOTK_GAMEPLAY_ITEM_WHEEL", UI_MENU_GAMEPLAY_ITEM_WHEEL, UI_MENU_GAMEPLAY_ITEM_WHEEL_DESC);
    opt_slider("TOTK_GAMEPLAY_ITEM_SENSITIVITY", UI_MENU_GAMEPLAY_ITEM_SENSITIVITY, 0.25f, 4.0f,
               UI_MENU_GAMEPLAY_ITEM_SENSITIVITY_DESC, 0.05f, "%.2fx");
    opt_toggle("TOTK_GAMEPLAY_ITEM_AD", UI_MENU_GAMEPLAY_ITEM_AD, UI_MENU_GAMEPLAY_ITEM_AD_DESC);

    opt_toggle("TOTK_GAMEPLAY_MAP_ZOOM", UI_MENU_GAMEPLAY_MAP_ZOOM, UI_MENU_GAMEPLAY_MAP_ZOOM_DESC);
    opt_slider("TOTK_GAMEPLAY_MAP_ZOOM_SENSITIVITY", UI_MENU_GAMEPLAY_MAP_ZOOM_SENSITIVITY, 0.25f, 4.0f,
               UI_MENU_GAMEPLAY_MAP_ZOOM_SENSITIVITY_DESC, 0.05f, "%.2fx");
}

// Analog sticks: one dead zone row per stick, falling back to TOTK_STICK_DEADZONE (both sticks) while unset. With a
// gamepad connected each row shows its stick's deflection now, before the dead zone: a drifting stick's resting value,
// to set it above.
static void rows_sticks(void) {
    opt_group(UI_MENU_GROUP_STICKS);
    double now[2];
    bool pad = input_pad_stick_percent(now) != 0;
    char stick_note[2][64];
    for (int s = 0; s < 2; s++)
        snprintf(stick_note[s], sizeof stick_note[s], menu_text(UI_MENU_STICK_DEADZONE_NOW), now[s]);
    opt_slider("TOTK_LSTICK_DEADZONE", UI_MENU_LSTICK_DEADZONE, 0, 50, UI_MENU_STICK_DEADZONE_DESC, 1, "%.0f %%",
               pad ? stick_note[0] : nullptr, "TOTK_STICK_DEADZONE");
    opt_slider("TOTK_RSTICK_DEADZONE", UI_MENU_RSTICK_DEADZONE, 0, 50, UI_MENU_STICK_DEADZONE_DESC, 1, "%.0f %%",
               pad ? stick_note[1] : nullptr, "TOTK_STICK_DEADZONE");
    opt_slider("TOTK_STICK_SENS", UI_MENU_STICK_SENS, 0.1f, 3, UI_MENU_STICK_SENS_DESC, 0.05f, "%.2f");
    opt_slider("TOTK_MAP_CURSOR_SPEED", UI_MENU_MAP_CURSOR_SPEED, 0.25f, 4, UI_MENU_MAP_CURSOR_SPEED_DESC, 0.05f, "%.2fx");
}

// Controls: how the devices behave, the controller first (layout, prompts, sticks, motion, rumble), then the mouse.
// The assignments themselves are on Keybinds.
static void tab_controls(float scale) {
    opt_begin("##controls", scale);
    opt_group(UI_MENU_GRP_CONTROLLER);
    static const UiTextId layout[] = {UI_MENU_PAD_LAYOUT_AUTO, UI_MENU_PAD_LAYOUT_NINTENDO, UI_MENU_PAD_LAYOUT_XBOX,
                                      UI_MENU_PAD_LAYOUT_WESTERN};
    opt_toggle("TOTK_GAMEPAD_ONLY", UI_MENU_GAMEPAD_ONLY, UI_MENU_GAMEPAD_ONLY_DESC);
    opt_choice("TOTK_PAD_LAYOUT", UI_MENU_PAD_LAYOUT, layout, 4, UI_MENU_PAD_LAYOUT_DESC, pad_layout_note());
    static const UiTextId prompts[] = {UI_MENU_PROMPTS_NINTENDO, UI_MENU_PROMPTS_XBOX, UI_MENU_PROMPTS_PLAYSTATION,
                                       UI_MENU_PROMPTS_PC};
    bool restart;
    const char *note = prompts_note(&restart);
    opt_choice("TOTK_PROMPTS", UI_MENU_PROMPTS, prompts, 4, UI_MENU_PROMPTS_DESC, note);
    folders_retry("##prompts_prepare", ROMFS_NEED_PROMPTS | ROMFS_NEED_SHAPED_PROMPTS);
    bool ask = restart && opt_button("##restart", UI_MENU_RESTART, UI_MENU_RESTART_DESC);
    rows_sticks();
    opt_group(UI_MENU_GRP_MOTION);
    opt_toggle("TOTK_MOTION", UI_MENU_MOTION, UI_MENU_MOTION_DESC);
    opt_toggle("TOTK_GYRO_CALIBRATION", UI_MENU_GYRO_CALIBRATION, UI_MENU_GYRO_CALIBRATION_DESC);
    if (input_gyro_calibration_enabled()) {
        // The row exists only while the switch is on: with the bias not applied there is nothing to calibrate and no
        // state to show.
        char pad[128] = "";
        int st = input_motion_calib_state(pad, sizeof pad);
        char status[192] = "";
        if (st == MOTION_CALIB_COLLECTING)
            snprintf(status, sizeof status, "%s", menu_text(UI_MENU_GYRO_CALIBRATE_WAIT));
        else if (st == MOTION_CALIB_DONE)
            snprintf(status, sizeof status, menu_text(UI_MENU_GYRO_CALIBRATED), pad);
        else if (st == MOTION_CALIB_FAILED)
            snprintf(status, sizeof status, "%s", menu_text(UI_MENU_GYRO_CALIBRATE_FAILED));
        else if (st == MOTION_CALIB_MOVED)
            snprintf(status, sizeof status, "%s", menu_text(UI_MENU_GYRO_CALIBRATE_MOVED));
        if (opt_button("##gyro_calib", UI_MENU_GYRO_CALIBRATE, UI_MENU_GYRO_CALIBRATE_DESC, status))
            input_motion_calibrate();
    }
    opt_toggle("TOTK_GYRO_AUTO_BIAS", UI_MENU_GYRO_AUTO_BIAS, UI_MENU_GYRO_AUTO_BIAS_DESC);
    opt_toggle("TOTK_GYRO_ROLL_FREE", UI_MENU_GYRO_ROLL_FREE, UI_MENU_GYRO_ROLL_FREE_DESC);
    opt_slider("TOTK_RUMBLE_STRENGTH", UI_MENU_RUMBLE_STRENGTH, 0, 300, UI_MENU_RUMBLE_STRENGTH_DESC, 10, "%.0f %%");
    opt_slider("TOTK_RUMBLE_CURVE", UI_MENU_RUMBLE_CURVE, 0.2f, 1.5f, UI_MENU_RUMBLE_CURVE_DESC, 0.05f, "%.2f");
    opt_toggle("TOTK_RUMBLE_TRIGGERS", UI_MENU_RUMBLE_TRIGGERS, UI_MENU_RUMBLE_TRIGGERS_DESC);
    opt_toggle("TOTK_RUMBLE_HD", UI_MENU_RUMBLE_HD, UI_MENU_RUMBLE_HD_DESC);
    opt_group(UI_MENU_GRP_MOUSE);
    static const UiTextId mouse_modes[] = {UI_MENU_MOUSE_STICK, UI_MENU_MOUSE_DIRECT};
    opt_choice("TOTK_MOUSE_MODE", UI_MENU_MOUSE_MODE, mouse_modes, 2, UI_MENU_MOUSE_MODE_DESC);
    {   // the mouse camera and the cursor capture (input.c mouse_camera_mode); 0 on the slider reads "Off"
        static const UiTextId mouse_camera[] = {UI_MENU_ON, UI_MENU_OFF, UI_MENU_AUTO};
        opt_choice("TOTK_MOUSE_CAMERA", UI_MENU_MOUSE_CAMERA, mouse_camera, 3, UI_MENU_MOUSE_CAMERA_DESC);
        char off_fmt[64], *o = off_fmt;   // the word as a printf format: any '%' in a translation doubled
        for (const char *p = menu_text(UI_MENU_OFF); *p && o < off_fmt + sizeof off_fmt - 2; p++) {
            if (*p == '%') *o++ = '%';
            *o++ = *p;
        }
        *o = 0;
        opt_slider("TOTK_MOUSE_SENS", UI_MENU_MOUSE_SENS, 0, 10, UI_MENU_MOUSE_SENS_DESC, 0.1f,
                   cfg_double("TOTK_MOUSE_SENS") <= 0 ? off_fmt : "%.1f");
    }
    if (rt_game_version == 143 && !strcmp(cfg_value("TOTK_MOUSE_MODE"), "direct"))   // mouse_direct.c, where it applies
        opt_slider("TOTK_MOUSE_AIM_SCALE", UI_MENU_MOUSE_AIM, 0.1f, 3, UI_MENU_MOUSE_AIM_DESC, 0.1f, "%.1fx");
    opt_toggle("TOTK_MENU_CURSOR", UI_MENU_MENU_CURSOR, UI_MENU_MENU_CURSOR_DESC);
    opt_toggle("TOTK_MAP_CLICK", UI_MENU_MAP_CLICK, UI_MENU_MAP_CLICK_DESC);
    opt_toggle("TOTK_DIALOGUE_CLICK", UI_MENU_DIALOGUE_CLICK, UI_MENU_DIALOGUE_CLICK_DESC);
    opt_toggle("TOTK_POINTER_IMAGE", UI_MENU_POINTER_IMAGE, UI_MENU_POINTER_IMAGE_DESC);
    rows_gameplay_tweaks();
    // PlayStation 5 DualSense: battery readout, opt-in adaptive triggers and lightbar LED.
    opt_group(UI_MENU_GROUP_DUALSENSE);
    {
        int bat_pct = -1, bat_state = PAD_POWER_NONE;
        char bat_val[64];
        if (!input_dualsense_connected()) {
            snprintf(bat_val, sizeof bat_val, "%s", menu_text(UI_MENU_DUALSENSE_NOT_CONNECTED));
        } else if (input_dualsense_battery(&bat_pct, &bat_state) && bat_pct >= 0) {
            if (bat_state == PAD_POWER_CHARGING)
                snprintf(bat_val, sizeof bat_val, menu_text(UI_MENU_DUALSENSE_BATTERY_CHARGING), bat_pct);
            else if (bat_state == PAD_POWER_CHARGED)
                snprintf(bat_val, sizeof bat_val, menu_text(UI_MENU_DUALSENSE_BATTERY_CHARGED), bat_pct);
            else
                snprintf(bat_val, sizeof bat_val, menu_text(UI_MENU_DUALSENSE_BATTERY_PCT), bat_pct);
        } else {
            snprintf(bat_val, sizeof bat_val, "%s", menu_text(UI_MENU_DUALSENSE_BATTERY_UNKNOWN));
        }
        opt_text_row("##dualsense_battery", menu_text(UI_MENU_DUALSENSE_BATTERY), bat_val, nullptr,
                     menu_text(UI_MENU_DUALSENSE_BATTERY_DESC), false);
    }
    opt_toggle("TOTK_DUALSENSE_TRIGGERS", UI_MENU_DUALSENSE_TRIGGERS, UI_MENU_DUALSENSE_TRIGGERS_DESC);
    opt_slider("TOTK_DUALSENSE_TRIGGER_STRENGTH", UI_MENU_DUALSENSE_TRIGGER_STRENGTH, 0, 100,
               UI_MENU_DUALSENSE_TRIGGER_STRENGTH_DESC, 5, "%.0f %%");
    static const UiTextId ds_led[] = {
        UI_MENU_DUALSENSE_LED_DEFAULT, UI_MENU_DUALSENSE_LED_OFF, UI_MENU_DUALSENSE_LED_GREEN,
        UI_MENU_DUALSENSE_LED_BLUE, UI_MENU_DUALSENSE_LED_GOLD, UI_MENU_DUALSENSE_LED_CRIMSON,
    };
    opt_choice("TOTK_DUALSENSE_LED", UI_MENU_DUALSENSE_LED, ds_led, 6, UI_MENU_DUALSENSE_LED_DESC);
    opt_end();
    if (ask) ask_popup("##restart_confirm");   // drawn by layout_dock, at the level BeginPopupModal looks it up
}

// Keybinds: all port hotkeys (screenshots, free camera, color bypass, quick save/load, cursor release, walk), fixed
// window shortcuts reference, and per-action Switch button/stick remapping (binds_page.cpp).
static void tab_keybinds(float scale) {
    opt_begin("##keybinds", scale);
    opt_group(UI_MENU_GROUP_HOTKEYS);
    {
        static const char *const combos[] = {"guide", "capture", "l+r", "none"};
        static char lr[128], note[64];
        snprintf(lr, sizeof lr, "%s + %s", binds_pad_label(PAD_L), binds_pad_label(PAD_R));
        const char *names[4] = {binds_pad_label(PAD_GUIDE), binds_pad_label(PAD_CAPTURE), lr, menu_text(UI_MENU_OFF)};
        opt_choice_list("TOTK_SCREENSHOT_PAD", UI_MENU_SCREENSHOT_PAD, combos, names, 4, UI_MENU_SCREENSHOT_PAD_DESC,
                        -1, pad_taken("TOTK_SCREENSHOT_PAD", note, sizeof note));
    }
    row_screenshot_key();
    {
        int supported = rt_game_version == 121 || rt_game_version == 143;
        UiTextId why = !supported ? UI_MENU_FREECAM_PAD_V143 : UI_MENU_FREECAM_OFF_NOTE;
        static const char *const combos[] = {"guide", "zl+zr+lstick", "zl+zr+rstick", "l+r+lstick", "l+r+rstick", "capture", "none"};
        static const int pads[][3] = {{PAD_GUIDE, PAD_NONE, PAD_NONE}, {PAD_ZL, PAD_ZR, PAD_LSTICK}, {PAD_ZL, PAD_ZR, PAD_RSTICK},
                                      {PAD_L, PAD_R, PAD_LSTICK}, {PAD_L, PAD_R, PAD_RSTICK},
                                      {PAD_CAPTURE, PAD_NONE, PAD_NONE}};
        enum { N = sizeof combos / sizeof *combos };
        static char shown[N - 1][128], note[64];
        const char *names[N];
        for (int i = 0; i < N - 1; i++) {
            if (pads[i][1] == PAD_NONE) snprintf(shown[i], sizeof shown[i], "%s", binds_pad_label(pads[i][0]));
            else snprintf(shown[i], sizeof shown[i], "%s + %s + %s", binds_pad_label(pads[i][0]),
                          binds_pad_label(pads[i][1]), binds_pad_label(pads[i][2]));
            names[i] = shown[i];
        }
        names[N - 1] = menu_text(UI_MENU_OFF);
        if (!freecam_available()) opt_disable_next(why);
        opt_choice_list("TOTK_FREECAM_PAD", UI_MENU_FREECAM_PAD, combos, names, N, UI_MENU_FREECAM_PAD_DESC,
                        -1, freecam_available() ? pad_taken("TOTK_FREECAM_PAD", note, sizeof note) : nullptr);
    }
    row_freecam_key();
    if (!freecam_available())
        opt_disable_next(rt_game_version == 121 || rt_game_version == 143 ? UI_MENU_FREECAM_OFF_NOTE : UI_MENU_FREECAM_PAD_V143);
    opt_toggle("TOTK_FREECAM_CYCLE", UI_MENU_FREECAM_CYCLE, UI_MENU_FREECAM_CYCLE_DESC);
    {
        int supported = rt_game_version == 121 || rt_game_version == 143;
        UiTextId why = !supported ? UI_MENU_FREECAM_PAD_V143 : UI_MENU_FREECAM_OFF_NOTE;
        static const char *const combos[] = {"zl+zr+south", "zl+zr+east", "l+r+south", "none"};
        static const int pads[][3] = {{PAD_ZL, PAD_ZR, PAD_SOUTH}, {PAD_ZL, PAD_ZR, PAD_EAST}, {PAD_L, PAD_R, PAD_SOUTH}};
        enum { N = sizeof combos / sizeof *combos };
        static char shown[N - 1][128], note[64];
        const char *names[N];
        for (int i = 0; i < N - 1; i++) {
            snprintf(shown[i], sizeof shown[i], "%s + %s + %s", binds_pad_label(pads[i][0]), binds_pad_label(pads[i][1]),
                     binds_pad_label(pads[i][2]));
            names[i] = shown[i];
        }
        names[N - 1] = menu_text(UI_MENU_OFF);
        if (!freecam_available()) opt_disable_next(why);
        opt_choice_list("TOTK_FREECAM_WARP_PAD", UI_MENU_FREECAM_WARP_PAD, combos, names, N, UI_MENU_FREECAM_WARP_PAD_DESC,
                        -1, freecam_available() ? pad_taken("TOTK_FREECAM_WARP_PAD", note, sizeof note) : nullptr);
    }
    row_freecam_warp_key();
    rows_freecam_slow();
    rows_freecam_hotkeys();
    {
        static const char *const combos[] = {"none", "guide", "capture", "l+r"};
        static char lr[128], note[64];
        snprintf(lr, sizeof lr, "%s + %s", binds_pad_label(PAD_L), binds_pad_label(PAD_R));
        const char *names[4] = {menu_text(UI_MENU_OFF), binds_pad_label(PAD_GUIDE), binds_pad_label(PAD_CAPTURE), lr};
        opt_choice_list("TOTK_HUD_TOGGLE_PAD", UI_MENU_HUD_TOGGLE_PAD, combos, names, 4, UI_MENU_HUD_TOGGLE_PAD_DESC,
                        -1, pad_taken("TOTK_HUD_TOGGLE_PAD", note, sizeof note));
    }
    row_hud_toggle_key();
    {
        static const char *const combos[] = {"none", "capture", "l+r+dpad_up", "zl+zr+dpad_up"};
        static char lr[128], zlzr[128], note[64];
        snprintf(lr, sizeof lr, "%s + %s + %s", binds_pad_label(PAD_L), binds_pad_label(PAD_R),
                 binds_pad_label(PAD_DPAD_UP));
        snprintf(zlzr, sizeof zlzr, "%s + %s + %s", binds_pad_label(PAD_ZL), binds_pad_label(PAD_ZR),
                 binds_pad_label(PAD_DPAD_UP));
        const char *names[4] = {menu_text(UI_MENU_OFF), binds_pad_label(PAD_CAPTURE), lr, zlzr};
        opt_choice_list("TOTK_DOF_MEASURE_PAD", UI_MENU_DOF_MEASURE_PAD, combos, names, 4, UI_MENU_DOF_MEASURE_PAD_DESC,
                        -1, pad_taken("TOTK_DOF_MEASURE_PAD", note, sizeof note));
    }
    row_dof_measure_key();
    {
        static const char *const combos[] = {"none", "capture", "l+r+dpad_down", "zl+zr+dpad_down"};
        static char lr[128], zlzr[128], note[64];
        snprintf(lr, sizeof lr, "%s + %s + %s", binds_pad_label(PAD_L), binds_pad_label(PAD_R),
                 binds_pad_label(PAD_DPAD_DOWN));
        snprintf(zlzr, sizeof zlzr, "%s + %s + %s", binds_pad_label(PAD_ZL), binds_pad_label(PAD_ZR),
                 binds_pad_label(PAD_DPAD_DOWN));
        const char *names[4] = {menu_text(UI_MENU_OFF), binds_pad_label(PAD_CAPTURE), lr, zlzr};
        opt_choice_list("TOTK_GLOSS_PICK_PAD", UI_MENU_GLOSS_PICK_PAD, combos, names, 4, UI_MENU_GLOSS_PICK_PAD_DESC,
                        -1, pad_taken("TOTK_GLOSS_PICK_PAD", note, sizeof note));
    }
    row_gloss_pick_key();
    {
        static const char *const combos[] = {"none", "capture", "l+r+dpad_left", "zl+zr+dpad_left"};
        static char lr[128], zlzr[128], note[64];
        snprintf(lr, sizeof lr, "%s + %s + %s", binds_pad_label(PAD_L), binds_pad_label(PAD_R),
                 binds_pad_label(PAD_DPAD_LEFT));
        snprintf(zlzr, sizeof zlzr, "%s + %s + %s", binds_pad_label(PAD_ZL), binds_pad_label(PAD_ZR),
                 binds_pad_label(PAD_DPAD_LEFT));
        const char *names[4] = {menu_text(UI_MENU_OFF), binds_pad_label(PAD_CAPTURE), lr, zlzr};
        opt_choice_list("TOTK_WORLD_LIGHT_PAD", UI_MENU_WLIGHT_PAD, combos, names, 4, UI_MENU_WLIGHT_PAD_DESC,
                        -1, pad_taken("TOTK_WORLD_LIGHT_PAD", note, sizeof note));
    }
    row_world_light_key();
    {
        static const char *const combos[] = {"none", "capture", "l+r+dpad_down", "zl+zr+dpad_down"};
        static char lr[128], zlzr[128], note[64];
        snprintf(lr, sizeof lr, "%s + %s + %s", binds_pad_label(PAD_L), binds_pad_label(PAD_R),
                 binds_pad_label(PAD_DPAD_DOWN));
        snprintf(zlzr, sizeof zlzr, "%s + %s + %s", binds_pad_label(PAD_ZL), binds_pad_label(PAD_ZR),
                 binds_pad_label(PAD_DPAD_DOWN));
        const char *names[4] = {menu_text(UI_MENU_OFF), binds_pad_label(PAD_CAPTURE), lr, zlzr};
        opt_choice_list("TOTK_EMITTER_PAD", UI_MENU_EMITTER_PAD, combos, names, 4, UI_MENU_EMITTER_PAD_DESC,
                        -1, pad_taken("TOTK_EMITTER_PAD", note, sizeof note));
    }
    row_emitter_key();
    rows_armor_keys();
    rows_first_person_keys();
    rows_ragdoll_keys();
    rows_chat_keys();
    rows_hood_keys();
    rows_pause_keys();
    rows_anim_keys();
    rows_zgw_pose_keys();
    {
        static const char *const combos[] = {"none", "l+r+north", "zl+zr+north"};
        static char lr[128], zlzr[128], note[64];
        snprintf(lr, sizeof lr, "%s + %s + %s", binds_pad_label(PAD_L), binds_pad_label(PAD_R),
                 binds_pad_label(PAD_NORTH));
        snprintf(zlzr, sizeof zlzr, "%s + %s + %s", binds_pad_label(PAD_ZL), binds_pad_label(PAD_ZR),
                 binds_pad_label(PAD_NORTH));
        const char *names[3] = {menu_text(UI_MENU_OFF), lr, zlzr};
        opt_choice_list("TOTK_SPAWN_AGAIN_PAD", UI_MENU_SPAWN_AGAIN_PAD, combos, names, 3, UI_MENU_SPAWN_AGAIN_PAD_DESC,
                        -1, pad_taken("TOTK_SPAWN_AGAIN_PAD", note, sizeof note));
    }
    row_spawn_again_key();
    {
        static const char *const combos[] = {"none", "capture", "l+r+dpad_down", "zl+zr+dpad_down"};
        static char lr[128], zlzr[128], note[64];
        snprintf(lr, sizeof lr, "%s + %s + %s", binds_pad_label(PAD_L), binds_pad_label(PAD_R),
                 binds_pad_label(PAD_DPAD_DOWN));
        snprintf(zlzr, sizeof zlzr, "%s + %s + %s", binds_pad_label(PAD_ZL), binds_pad_label(PAD_ZR),
                 binds_pad_label(PAD_DPAD_DOWN));
        const char *names[4] = {menu_text(UI_MENU_OFF), binds_pad_label(PAD_CAPTURE), lr, zlzr};
        opt_choice_list("TOTK_COLOR_BYPASS_PAD", UI_MENU_CG_BYPASS_PAD, combos, names, 4, UI_MENU_CG_BYPASS_PAD_DESC,
                        -1, pad_taken("TOTK_COLOR_BYPASS_PAD", note, sizeof note));
    }
    row_color_bypass_key();
    {
        static const char *const combos[] = {"none", "capture", "l+r+dpad_up", "zl+zr+dpad_up"};
        static char lr[128], zlzr[128], note[64];
        snprintf(lr, sizeof lr, "%s + %s + %s", binds_pad_label(PAD_L), binds_pad_label(PAD_R),
                 binds_pad_label(PAD_DPAD_UP));
        snprintf(zlzr, sizeof zlzr, "%s + %s + %s", binds_pad_label(PAD_ZL), binds_pad_label(PAD_ZR),
                 binds_pad_label(PAD_DPAD_UP));
        const char *names[4] = {menu_text(UI_MENU_OFF), binds_pad_label(PAD_CAPTURE), lr, zlzr};
        opt_choice_list("TOTK_EFFECTS_BYPASS_PAD", UI_MENU_FX_BYPASS_PAD, combos, names, 4,
                        UI_MENU_FX_BYPASS_PAD_DESC, -1, pad_taken("TOTK_EFFECTS_BYPASS_PAD", note, sizeof note));
    }
    row_effects_bypass_key();
    row_quicksave_key();
    row_quickload_key();
    row_cursor_key();
    row_walk_key();
    if (opt_button("##hotkeys_reset", UI_MENU_HOTKEYS_RESET, UI_MENU_HOTKEYS_RESET_DESC)) {
        static const char *const kReset[] = {
            "SCREENSHOT_PAD", "SCREENSHOT_KEY", "FREECAM_PAD", "FREECAM_KEY", "FREECAM_CYCLE", "FREECAM_EXIT_PAD", "FREECAM_EXIT_KEY", "FREECAM_WARP_PAD", "FREECAM_WARP_KEY",
            "FREECAM_SLOW_PAD", "FREECAM_SLOW_KEY",
            "FREECAM_BACK_PAD", "FREECAM_BACK_KEY",
            "FREECAM_UNDO_PAD", "FREECAM_UNDO_KEY",
            "FREECAM_PATH_ADD_PAD", "FREECAM_PATH_ADD_KEY",
            "FREECAM_PATH_PLAY_PAD", "FREECAM_PATH_PLAY_KEY",
            "FREECAM_VIEW_NEXT_PAD", "FREECAM_VIEW_NEXT_KEY",
            "FREECAM_VIEW_SAVE_PAD", "FREECAM_VIEW_SAVE_KEY",
            "FREECAM_LOCK_PAD", "FREECAM_LOCK_KEY",
            "FREECAM_FLIGHT_REC_PAD", "FREECAM_FLIGHT_REC_KEY",
            "FREECAM_FLIGHT_PLAY_PAD", "FREECAM_FLIGHT_PLAY_KEY",
            "COLOR_BYPASS_PAD", "EFFECTS_BYPASS_PAD", "EFFECTS_BYPASS_KEY",
            "COLOR_BYPASS_KEY", "QUICKSAVE_KEY", "QUICKLOAD_KEY", "CURSOR_KEY", "WALK_KEY",
            "HUD_TOGGLE_KEY", "HUD_TOGGLE_PAD", "DOF_MEASURE_KEY", "DOF_MEASURE_PAD", "GLOSS_PICK_KEY", "GLOSS_PICK_PAD",
            "WORLD_LIGHT_KEY", "WORLD_LIGHT_PAD", "ARMOR_NEXT_KEY", "ARMOR_BACK_KEY", "ARMOR_NEXT_PAD", "ARMOR_BACK_PAD",
            "FIRST_PERSON_KEY", "FIRST_PERSON_PAD", "RAGDOLL_KEY", "RAGDOLL_PAD", "HOOD_KEY", "HOOD_PAD", "ANIM_KEY", "ANIM_PAD",
            "ZGW_POSE_KEY", "ZGW_POSE_PAD",
            "COOP_CHAT_KEY", "COOP_LOCAL_KEY", "COOP_PRIVATE_KEY", "COOP_TEAM_KEY",
            "COOP_QUICK_PAD", "COOP_LOCAL_PAD", "COOP_PRIVATE_PAD", "COOP_TEAM_PAD",
            "PAUSE_KEY", "PAUSE_PAD",
            "SPAWN_AGAIN_KEY", "SPAWN_AGAIN_PAD", "EMITTER_KEY", "EMITTER_PAD",
        };
        int n = cfg_reset(kReset, (int)(sizeof kReset / sizeof *kReset));
        opt_save_soon();
        rt_log("menu: reset %d port hotkeys", n);
    }

    opt_group(UI_MENU_GROUP_FIXED_SHORTCUTS);
    {
        opt_text_row("##fixed_menu", menu_text(UI_MENU_FIXED_MENU), "F1 / Esc", "Minus + Plus",
                     menu_text(UI_MENU_FIXED_MENU_DESC), false);
        opt_text_row("##fixed_overlay", menu_text(UI_MENU_PERF_OVERLAY), "F10", "L3 + R3",
                     menu_text(UI_MENU_FIXED_OVERLAY_DESC), false);
        opt_text_row("##fixed_fullscreen", menu_text(UI_MENU_FULLSCREEN), "F11", nullptr,
                     menu_text(UI_MENU_FIXED_FULLSCREEN_DESC), false);
        opt_text_row("##fixed_flight", menu_text(UI_MENU_FLIGHT), "F8", nullptr, menu_text(UI_MENU_FIXED_FLIGHT_DESC),
                     false);
        opt_text_row("##fixed_report", menu_text(UI_MENU_PROBLEM_REPORT), "Ctrl+F8", nullptr,
                     menu_text(UI_MENU_FIXED_REPORT_DESC), false);
    }

    // The prompts note when the layout change needs a restart for the game's prompts to follow, else the layout in use.
    bool prompts_restart;
    const char *prompts = prompts_note(&prompts_restart);
    binds_rows(scale, prompts_restart ? prompts : pad_layout_note());
    opt_end();
    binds_after_page();
}

// The Menu tab's two rows (the menu language and Discord Rich Presence) moved into General, next to the game's own
// language; a tab of its own for two rows was not worth the space in the tab bar.

static void reset_all(void);
static void reset_confirm(void) {
    // the confirmation, over the menu; Cancel has the cursor first
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("##reset_confirm", nullptr,
                               ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted(menu_text(UI_MENU_RESET_CONFIRM));
        ImGui::Spacing();
        const char *yes = menu_text(UI_MENU_RESET_YES), *no = menu_text(UI_MENU_RESET_NO);
        const ImGuiStyle &st = ImGui::GetStyle();
        float bw = fmaxf(ImGui::CalcTextSize(yes).x, ImGui::CalcTextSize(no).x) + st.FramePadding.x * 4;
        bool close = false;
        if (ImGui::Button(no, ImVec2(bw, 0))) close = true;
        if (ImGui::IsWindowAppearing()) ImGui::SetItemDefaultFocus();
        ImGui::SameLine();
        if (ImGui::Button(yes, ImVec2(bw, 0))) {
            reset_all();
            close = true;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false))
            close = true;
        if (close) {
            ImGui::CloseCurrentPopup();
            opt_focus_key("##reset");   // back on the row it came from
        }
        ImGui::EndPopup();
    }
}

// ---- Advanced: the testing and troubleshooting keys, the bug report helpers and the reset of every setting

// A thread count with no fixed default: Automatic (unset), then the common counts.
static void row_threads(const char *key, UiTextId label, UiTextId desc) {
    static const char *const vals[] = {"", "1", "2", "4", "6", "8", "12", "16", "24", "32", "48", "64"};
    enum { N = sizeof vals / sizeof *vals };
    const char *names[N];
    names[0] = menu_text(UI_MENU_AUTO);
    for (int i = 1; i < N; i++) names[i] = vals[i];
    opt_choice_list(key, label, vals, names, N, desc);
}

// The chunked replay's recording threads: Off, then the counts; the note under the value is what this run uses, which
// a change replaces only after a restart.
static void row_replay_workers(void) {
    static const char *const vals[] = {"0", "2", "3", "4", "6", "8", "12", "16"};
    enum { N = sizeof vals / sizeof *vals };
    const char *names[N];
    names[0] = menu_text(UI_MENU_OFF);
    for (int i = 1; i < N; i++) names[i] = vals[i];
    static char now[64];
    char n[16];
    int w = vk_exec_replay_workers();
    snprintf(n, sizeof n, "%d", w);
    if (w >= 0) snprintf(now, sizeof now, menu_text(UI_MENU_REPLAY_WORKERS_NOW), w ? n : menu_text(UI_MENU_OFF));
    opt_choice_list("TOTK_REPLAY_WORKERS", UI_MENU_REPLAY_WORKERS, vals, names, N, UI_MENU_REPLAY_WORKERS_DESC, -1,
                    w >= 0 ? now : nullptr);
}

// A free-text key shown as Off (unset) / On (value set): On writes on_value, any set value reads as On.
static void row_set_or_not(const char *key, UiTextId label, UiTextId desc, const char *on_value) {
    const char *vals[] = {"", on_value}, *names[] = {menu_text(UI_MENU_OFF), menu_text(UI_MENU_ON)};
    opt_choice_list(key, label, vals, names, 2, desc, *cfg_value(key) ? 1 : 0);
}

static bool validation_layer_present(void) {
    static int have = -1;
    if (have < 0) {
        uint32_t n = 0;
        vkEnumerateInstanceLayerProperties(&n, nullptr);
        VkLayerProperties *l = (VkLayerProperties *)calloc(n ? n : 1, sizeof *l);
        if (l && vkEnumerateInstanceLayerProperties(&n, l) >= 0)
            for (uint32_t i = 0; i < n && have <= 0; i++) have = !strcmp(l[i].layerName, "VK_LAYER_KHRONOS_validation");
        free(l);
        if (have < 0) have = 0;
    }
    return have != 0;
}

// Every setting the menu shows back to its default (the environment's keys stay), written to totk.ini.
// C on purpose: tests/menu_reset_bindings_test.py compiles this body as C against cfg.c.
static void reset_all(void) {
    // Left alone: Dream Home sizes the house save arrays at start, and turning it off with more rooms than the game's
    // own limit costs the rooms past it (its description says so). Its own row still turns it off.
    static const char *const keep[] = {"DREAM_HOME"};
    int metas = 0;
    while (cfg_meta_at(metas)) metas++;
    // cfg.c's whole table, however long, then the Controls tab's bindings
    const char **keys = (const char **)malloc(sizeof *keys * (size_t)(metas + ACTION_COUNT));
    if (!keys) return;
    int n = 0;
    for (int i = 0; i < metas; i++) {
        const char *k = cfg_meta_at(i)->key;
        int kept = 0;
        for (size_t j = 0; j < sizeof keep / sizeof *keep; j++) kept |= !strcmp(keep[j], k);
        if (!kept) keys[n++] = k;
    }
    char bindings[ACTION_COUNT][BINDS_KEY_LEN];
    const char *bind_keys[ACTION_COUNT];
    binds_setting_keys(bindings, bind_keys);
    for (int a = 0; a < ACTION_COUNT; a++) keys[n++] = bind_keys[a];
    int done = cfg_reset(keys, n);
    free(keys);
    opt_save_soon();
    rt_log("menu: reset %d settings to their defaults", done);
}

static void tab_advanced(float scale) {
    static ActionNote copy_note, log_note, reports_note;
    opt_begin("##advanced", scale);
    // Problem reports first: the rows every player may be asked for, above the warning that covers the tuning below
    opt_group(UI_MENU_GROUP_REPORT);
    opt_toggle("TOTK_PROBLEM_REC", UI_MENU_PROBLEM_REC, UI_MENU_PROBLEM_REC_DESC);
    const char *rval = menu_text(problem_report_busy() ? UI_MENU_PROBLEM_REPORT_SAVING : UI_MENU_PROBLEM_REPORT_SAVE);
    if (opt_text_row("##problem_report", menu_text(UI_MENU_PROBLEM_REPORT), rval, "Ctrl+F8",
                     menu_text(UI_MENU_PROBLEM_REPORT_DESC), false) == 2)
        menu_problem_report();
    if (opt_button("##open_reports", UI_MENU_OPEN_REPORTS, UI_MENU_OPEN_REPORTS_DESC,
                   action_value(reports_note, UI_MENU_OPEN_REPORTS))) {
        char dir[PLAT_PATH_MAX];
        problem_report_folder(dir, sizeof dir);
        plat_file_mkdir_p(dir);
        if (!plat_open_folder(dir)) action_done(reports_note, false);   // success shows as the opened folder
    }
    opt_text(UI_MENU_ADV_WARNING, true);

    opt_group(UI_MENU_GROUP_SCHED);
    static const UiTextId preempt[] = {UI_MENU_PREEMPT_OFF, UI_MENU_PREEMPT_ON, UI_MENU_PREEMPT_INHERIT};   // 0|1|2
    opt_choice("TOTK_ASYNC_PREEMPT", UI_MENU_ASYNC_PREEMPT, preempt, 3, UI_MENU_ASYNC_PREEMPT_DESC);
    opt_toggle("TOTK_HOST_CHECKPOINT", UI_MENU_HOST_CHECKPOINT, UI_MENU_HOST_CHECKPOINT_DESC);
    opt_toggle("TOTK_SYNC_AHEAD", UI_MENU_SYNC_AHEAD, UI_MENU_SYNC_AHEAD_DESC);
    opt_toggle("TOTK_REPLAY_ASYNC", UI_MENU_REPLAY_ASYNC, UI_MENU_REPLAY_ASYNC_DESC);
    row_replay_workers();
    opt_toggle("TOTK_TIMER_1MS", UI_MENU_TIMER_1MS, UI_MENU_TIMER_1MS_DESC);

    opt_group(UI_MENU_GROUP_SHADERS);
    static const UiTextId wait[] = {UI_MENU_PIPE_WAIT_DEFAULT, UI_MENU_PIPE_WAIT_DRAW};
    opt_choice("TOTK_PIPE_WAIT", UI_MENU_PIPE_WAIT, wait, 2, UI_MENU_PIPE_WAIT_DESC);
    static const UiTextId skip[] = {UI_MENU_PIPE_SKIP_STRICT, UI_MENU_PIPE_SKIP_ANY, UI_MENU_PIPE_SKIP_FULLSCREEN};
    opt_choice("TOTK_PIPE_SKIP", UI_MENU_PIPE_SKIP, skip, 3, UI_MENU_PIPE_SKIP_DESC);
    opt_toggle("TOTK_LIB_PREBUILD", UI_MENU_LIB_PREBUILD, UI_MENU_LIB_PREBUILD_DESC);
    row_threads("TOTK_LIB_PREBUILD_THREADS", UI_MENU_LIB_PREBUILD_THREADS, UI_MENU_LIB_PREBUILD_THREADS_DESC);
    opt_toggle("TOTK_PIPE_PREBUILD", UI_MENU_PIPE_PREBUILD, UI_MENU_PIPE_PREBUILD_DESC);
    row_threads("TOTK_PREWARM_XLATE", UI_MENU_PREWARM_XLATE, UI_MENU_PREWARM_XLATE_DESC);
    opt_toggle("TOTK_GPL", UI_MENU_GPL, UI_MENU_GPL_DESC);

    opt_group(UI_MENU_GROUP_TEXMEM);
    static const UiTextId astc[] = {UI_MENU_ASTC_AUTO, UI_MENU_ASTC_GPU, UI_MENU_ASTC_NATIVE, UI_MENU_ASTC_CPU};
    opt_choice("TOTK_ASTC", UI_MENU_ASTC, astc, 4, UI_MENU_ASTC_DESC);
    static const UiTextId mem[] = {UI_MENU_MEMORY_AUTO, UI_MENU_MEMORY_IMPORT, UI_MENU_MEMORY_MIRROR,
                                   UI_MENU_MEMORY_VERIFY};
    opt_choice("TOTK_MEMORY", UI_MENU_MEMORY, mem, 4, UI_MENU_MEMORY_DESC);
    opt_toggle("TOTK_TEX_ALIAS", UI_MENU_TEX_ALIAS, UI_MENU_TEX_ALIAS_DESC);
    opt_slider("TOTK_TEX_VRAM_PRESSURE", UI_MENU_TEX_VRAM_PRESSURE, 0, 100, UI_MENU_TEX_VRAM_PRESSURE_DESC, 1, "%.0f%%");
    static const UiTextId astc_bc[] = {UI_MENU_AUTO, UI_MENU_OFF, UI_MENU_ON};   // unset, 0, 1
    opt_choice("TOTK_ASTC_BC", UI_MENU_ASTC_BC, astc_bc, 3, UI_MENU_ASTC_BC_DESC);

    opt_group(UI_MENU_GROUP_FIXES);
    opt_toggle("TOTK_LOD_GUARD", UI_MENU_LOD_GUARD, UI_MENU_LOD_GUARD_DESC);
    opt_toggle("TOTK_FIX_C0", UI_MENU_FIX_C0, UI_MENU_FIX_C0_DESC);
    opt_toggle("TOTK_FIX_ZERO", UI_MENU_FIX_ZERO, UI_MENU_FIX_ZERO_DESC);
    opt_toggle("TOTK_BIND_SKIP", UI_MENU_BIND_SKIP, UI_MENU_BIND_SKIP_DESC);
    opt_toggle("TOTK_SHADER_MEMO", UI_MENU_SHADER_MEMO, UI_MENU_SHADER_MEMO_DESC);
    opt_toggle("TOTK_PIPE_MEMO", UI_MENU_PIPE_MEMO, UI_MENU_PIPE_MEMO_DESC);
    opt_toggle("TOTK_TEX_MEMO", UI_MENU_TEX_MEMO, UI_MENU_TEX_MEMO_DESC);
    opt_toggle("TOTK_DESC_TEMPLATE", UI_MENU_DESC_TEMPLATE, UI_MENU_DESC_TEMPLATE_DESC);
    opt_toggle("TOTK_PUSH_SKIP", UI_MENU_PUSH_SKIP, UI_MENU_PUSH_SKIP_DESC);
    opt_slider("TOTK_SPLIT_DRAWS", UI_MENU_SPLIT_DRAWS, 0, 1000, UI_MENU_SPLIT_DRAWS_DESC, 8, "%.0f");

    opt_group(UI_MENU_GROUP_VULKAN);
    if (!validation_layer_present() && !cfg_bool("TOTK_VK_VALIDATION")) opt_disable_next(UI_MENU_VK_VALIDATION_MISSING);
    opt_toggle("TOTK_VK_VALIDATION", UI_MENU_VK_VALIDATION, UI_MENU_VK_VALIDATION_DESC);
    static const UiTextId dyn[] = {UI_MENU_AUTO, UI_MENU_OFF, UI_MENU_ON};   // unset, 0, 1
    opt_choice("TOTK_VK_DYN_VERTEX", UI_MENU_VK_DYN_VERTEX, dyn, 3, UI_MENU_VK_DYN_VERTEX_DESC);
    opt_choice("TOTK_VK_DYN_A2C", UI_MENU_VK_DYN_A2C, dyn, 3, UI_MENU_VK_DYN_A2C_DESC);
    opt_toggle("TOTK_VK_SUBGROUP_PIN", UI_MENU_VK_SUBGROUP_PIN, UI_MENU_VK_SUBGROUP_PIN_DESC);

    opt_group(UI_MENU_GROUP_DIAG);
    row_set_or_not("TOTK_TRACE", UI_MENU_TRACE, UI_MENU_TRACE_DESC, "perf");
    opt_toggle("TOTK_FLIGHT", UI_MENU_FLIGHT, UI_MENU_FLIGHT_DESC);
    opt_slider("TOTK_FLIGHT_SPIKE_MS", UI_MENU_FLIGHT_SPIKE_MS, 20, 1000, UI_MENU_FLIGHT_SPIKE_MS_DESC, 10, "%.0f");
    opt_choice("TOTK_PASS_CRUMBS", UI_MENU_PASS_CRUMBS, dyn, 3, UI_MENU_PASS_CRUMBS_DESC);   // vk_crumbs.c pass marks
    static char rec_path[600];   // the recording goes beside the log
    if (!rec_path[0]) {
        char dir[512];
        snprintf(rec_path, sizeof rec_path, "%s/input-record.txt", sysinfo_log_folder(dir, sizeof dir) ? dir : ".");
    }
    row_set_or_not("TOTK_INPUT_RECORD", UI_MENU_INPUT_RECORD, UI_MENU_INPUT_RECORD_DESC, rec_path);
    if (opt_button("##open_log", UI_MENU_OPEN_LOG, UI_MENU_OPEN_LOG_DESC, action_value(log_note, UI_MENU_OPEN_LOG))) {
        char dir[512];
        bool ok = sysinfo_log_folder(dir, sizeof dir) && plat_open_folder(dir);
        if (!ok) action_done(log_note, false);   // success shows as the opened folder
    }
    if (opt_button("##copy_info", UI_MENU_COPY_INFO, UI_MENU_COPY_INFO_DESC,
                   action_value(copy_note, UI_MENU_COPY_INFO_DONE))) {
        static char text[16384];
        action_done(copy_note, sysinfo_text(text, sizeof text) > 0 && plat_clipboard_set(text));
    }
    bool ask = opt_button("##reset", UI_MENU_RESET, UI_MENU_RESET_DESC);
    opt_end();
    if (ask) ask_popup("##reset_confirm");
}

// ---- Quality of life: tweaks that change how the game plays rather than how it looks. Each is a code patch set from the
// version's patch table, so a switch costs one byte load at its site and takes effect at once (no restart, no memory
// write of ours). The page grows as the others land: shield surfing goes here too.
extern "C" int rt_patch_set(const char *name);
extern "C" void rt_patch_switch(int set, int on);
extern "C" int mods_descend_usable(void);
extern "C" int mods_descend_state(const char **by);
extern "C" int dream_home_refused(void);   // dream_home.c
extern "C" int descend_own_on(void);

// A setting alone does not move a patch set: only cheats.c, mods.c and frame_rate.c call rt_patch_switch, because they
// own their switches. The QOL rows own theirs, so this applies them, every frame the settings changed (cfg_version), so a
// row, totk.ini, the menu test hook and "Reset all settings" all move the set without the QOL tab open. A site reads its
// byte every execution, so the Ultrahand limit changes on the next attach and the durability reads on the next frame,
// with no restart. A table without the set (1.1.0 for durability_numbers) returns -1 and nothing moves.
static void qol_apply(void) {
    static unsigned seen;
    static int first = 1;
    unsigned v = cfg_set_version();
    if (!first && v == seen) return;
    first = 0, seen = v;
    static const struct { const char *set, *key; } owned[] = {
        {"ultrahand", "TOTK_ULTRAHAND_PARTS"},
        {"free_autobuild", "TOTK_FREE_AUTOBUILD"},
        {"autobuild_look", "TOTK_AUTOBUILD_NORMAL_LOOK"},
        {"durability_numbers", "TOTK_DURABILITY_NUMBERS"},
        {"durability_mult", "TOTK_DURABILITY_MULT"},
        {"full_set_bonus", "TOTK_FULL_SET_BONUS"},
        {"map_travel", "TOTK_MAP_TRAVEL"},
        {"auto_attach", "TOTK_AUTO_ATTACH"},
        {"descend", "TOTK_DESCEND"}};
    static int applied[sizeof owned / sizeof *owned] = {-1, -1, -1, -1, -1, -1, -1, -1};
    for (size_t i = 0; i < sizeof owned / sizeof *owned; i++) {
        // the built-in Descend runs only where mods.c could store its data and no enabled mod replaces it
        // (mods_exefs.c descend_apply) and the port's own Descend is off (descend.c descend_init, DESCEND_OWN); otherwise its
        // set stays off whatever the row says
        const bool usable = strcmp(owned[i].set, "descend") || (mods_descend_usable() && !descend_own_on());
        // the durability slider's 1 (and an older 0) is the game's wear: its set is off below 1x and at it
        const bool on = strcmp(owned[i].set, "durability_mult") ? cfg_bool(owned[i].key) != 0
                                                                 : cfg_double(owned[i].key) > 1.0;
        const int set = rt_patch_set(owned[i].set), want = usable && on ? 1 : 0;
        if (set >= 0 && applied[i] != want) {
            rt_patch_switch(set, want);
            applied[i] = want;
        }
    }
}

// ---- Armor sets (armor_sets.c): the switch, a row that saves the outfit as a new set, every saved set on its own line
// (quick sets first), then the set picked from the list: its pieces and the rows that wear, name, wear automatically,
// overwrite and clear it.

// The line under a set's name: defense, effects (each once) and the set bonus when the three pieces earn it.
static void armor_summary(const ArmorSetState *ss, char *out, size_t cap) {
    ArmorPiece pc[ARMOR_PARTS];
    // the set bonus row lowers the stars a piece needs (armor_sets.c host_set_bonus): one star (rank 2) or none
    const char *rule = cfg_value("TOTK_FULL_SET_BONUS");
    const int need = !strcmp(rule, "any") ? 1 : !strcmp(rule, "star1") ? 2 : 99;
    int defense = 0, n = 0, same = 1, ranked = 1;
    const char *seen[ARMOR_PARTS * ARMOR_FX];
    char fx_buf[ARMOR_PARTS * ARMOR_FX][48];
    std::string line;
    for (int p = 0; p < ARMOR_PARTS; p++) {
        if (!ss->set.actor[p][0]) {
            same = 0;
            continue;
        }
        armor_piece(ss->set.actor[p], &pc[p]);
        if (pc[p].defense > 0) defense += pc[p].defense;
        if (!pc[p].series[0] || (p && (!ss->set.actor[0][0] || strcmp(pc[p].series, pc[0].series)))) same = 0;
        if (!pc[p].bonus && pc[p].rank < need) ranked = 0;
        for (int f = 0; f < pc[p].nfx; f++) {
            bool dup = false;
            for (int k = 0; k < n; k++) dup = dup || !strcmp(seen[k], pc[p].fx[f]);
            if (dup) continue;
            seen[n] = pc[p].fx[f];
            if (!line.empty()) line += ", ";
            line += armor_fx_text(pc[p].fx[f], fx_buf[n], sizeof fx_buf[n]);
            n++;
        }
    }
    char head[64];
    snprintf(head, sizeof head, menu_text(UI_MENU_ARMOR_DEFENSE), defense);
    std::string all = head;
    if (!line.empty()) all += " · " + line;
    char bonus[ARMOR_FX][48], buf[48];
    int nb = same && ranked ? armor_series_bonus(pc[0].series, bonus) : 0;
    for (int b = 0; b < nb; b++) {
        all += b ? ", " : std::string(" · ") + menu_text(UI_MENU_ARMOR_BONUS) + ": ";
        all += armor_fx_text(bonus[b], buf, sizeof buf);
    }
    snprintf(out, cap, "%s", all.c_str());
}

// The guest thread publishes actor names only. Read packs on a worker and publish the finished
// table before the menu uses it. Only one worker owns the table at a time.
static ArmorPouch catalog;
static ArmorPiece pieces[ARMOR_POUCH_SIZE];
static std::atomic<bool> reading_armor;
static constexpr int icon_cols = 20, icon_width = icon_cols * ARMOR_ICON;
static std::vector<unsigned char> icon_pixels;
static bool icon_present[ARMOR_POUCH_SIZE], icons_changed;

static void read_armor(void *) {
    int height = (catalog.count + icon_cols - 1) / icon_cols * ARMOR_ICON;
    icon_pixels.assign(icon_width * height * 4, 0);
    int decoded = 0;
    for (int i = 0; i < catalog.count; i++) {
        armor_piece(catalog.actor[i], &pieces[i]);
        int start = (i / icon_cols * icon_width + i % icon_cols) * ARMOR_ICON;
        icon_present[i] = armor_icon(catalog.actor[i], icon_pixels.data() + start * 4, icon_width * 4);
        decoded += icon_present[i];
    }
    rt_log("armor browser: %d of %d icons loaded", decoded, catalog.count);
    icons_changed = true;
    reading_armor.store(false);
}

static std::vector<wardrobe::Group> armor_groups;
static std::vector<std::string> armor_search;
static bool armor_ready;

// Start warming the cache as soon as the menu opens so focusing a row does not scroll
// to the wrong place when the list arrives.
static bool prepare_armor_browser(void) {
    if (!cfg_bool("TOTK_ARMOR_BROWSER")) return false;
    static uint64_t refresh;
    uint64_t now = plat_now_ns();
    if (now - refresh > 2000000000ull) {
        armor_sets_refresh();
        refresh = now;
    }
    static bool rebuild;
    ArmorPouch latest;
    if (reading_armor.load() || !armor_pouch_snapshot(&latest)) return false;
    if (latest.capacity != catalog.capacity || latest.count != catalog.count ||
        memcmp(latest.actor, catalog.actor, latest.count * ARMOR_ACTOR)) {
        catalog = latest;
        rebuild = true;
        reading_armor.store(true);
        if (!plat_thread_spawn(read_armor, nullptr, "armor browser", 0)) read_armor(nullptr);
        return false;
    }
    memcpy(catalog.worn, latest.worn, sizeof catalog.worn);
    if (rebuild) {
        armor_groups = wardrobe::group(catalog, pieces);
        armor_search.resize(catalog.count);
        for (auto &g : armor_groups) {
            for (int i : g.items) {
                std::string text = std::string(pieces[i].name) + " " + g.title + " " + pieces[i].series;
                for (int j = 0; j < pieces[i].nfx; j++) {
                    char buf[64];
                    std::string effect = armor_fx_text(pieces[i].fx[j], buf, sizeof buf);
                    g.search += " " + effect;
                    text += " " + effect;
                }
                armor_search[i] = wardrobe::fold(text);
            }
            g.search = wardrobe::fold(g.search);
        }
        rt_log("armor browser: %d pieces in %zu rows", catalog.count, armor_groups.size());
        rebuild = false;
    }
    return true;
}

// Dye outfit (armor_dye.c): the worn pieces' dyes, and ZGW's colors when its fields are in the save. The rows show once
// a save is loaded.
static void rows_dye(void) {
    static ArmorDyeState s;
    if (!armor_dye_state(&s)) return;
    const char *dyes[ARMOR_DYES + 1];
    for (int i = 0; i < ARMOR_DYES; i++) dyes[i] = menu_text((UiTextId)(UI_MENU_DYE_0 + i));
    dyes[ARMOR_DYES] = menu_text(UI_MENU_DYE_MIXED);
    static ArmorPiece pc[ARMOR_PARTS];
    int common = -1, can = 0;
    for (int p = 0; p < ARMOR_PARTS; p++) {
        if (s.actor[p][0]) armor_piece(s.actor[p], &pc[p]);
        if (!s.actor[p][0] || !pc[p].dyeable) continue;
        common = !can || common == s.dye[p] ? s.dye[p] : ARMOR_DYES;
        can++;
    }
    const char *desc = menu_text(UI_MENU_DYE_DESC);
    opt_group(UI_MENU_GRP_DYE);
    int cur = can ? common : 0, was = cur;
    if (!can) opt_disable_next(UI_MENU_DYE_CANNOT);
    if ((opt_pick_text("##dye_all", menu_text(UI_MENU_DYE_ALL), dyes, common == ARMOR_DYES ? ARMOR_DYES + 1 : ARMOR_DYES,
                       &cur, desc) || cur != was) && cur < ARMOR_DYES)
        armor_dye_wear(ARMOR_PARTS, cur);
    static const char *const ids[ARMOR_PARTS] = {"##dye_head", "##dye_body", "##dye_legs"};
    const UiTextId names[ARMOR_PARTS] = {UI_MENU_DYE_HEAD, UI_MENU_DYE_BODY, UI_MENU_DYE_LEGS};
    for (int p = 0; p < ARMOR_PARTS; p++) {
        const bool worn = s.actor[p][0];
        if (!worn) opt_disable_next(UI_MENU_DYE_NOTHING);
        else if (!pc[p].dyeable) opt_disable_next(UI_MENU_DYE_CANNOT);
        cur = was = s.dye[p];
        if (opt_pick_text(ids[p], menu_text(names[p]), dyes, ARMOR_DYES, &cur, desc, worn ? pc[p].name : nullptr) ||
            cur != was)
            armor_dye_wear(p, cur);
    }
    if (!s.zgw) return;
    opt_group(UI_MENU_GRP_ZGW_COLORS);
    bool own = false;
    for (int k = 0; k < ARMOR_LOOKS; k++) own |= s.own[k] != 0;
    // what the player chose here holds for the clothes it was chosen in; other clothes start with what they have
    static int scope = -1;
    static char scope_for[ARMOR_PARTS][ARMOR_ACTOR];
    if (memcmp(scope_for, s.actor, sizeof scope_for)) memcpy(scope_for, s.actor, sizeof scope_for), scope = -1;
    const char *scopes[2] = {menu_text(UI_MENU_ZGWC_SCOPE_ALL), menu_text(UI_MENU_ZGWC_SCOPE_OWN)};
    cur = was = scope < 0 ? own : scope;
    if (opt_pick_text("##zgwc_scope", menu_text(UI_MENU_ZGWC_SCOPE), scopes, 2, &cur, menu_text(UI_MENU_ZGWC_SCOPE_DESC)) ||
        cur != was)
        scope = cur;
    static const char *const look_ids[ARMOR_LOOKS] = {"##zgwc_skin", "##zgwc_hair", "##zgwc_eyes", "##zgwc_nails"};
    const UiTextId looks[ARMOR_LOOKS] = {UI_MENU_ZGWC_SKIN, UI_MENU_ZGWC_HAIR, UI_MENU_ZGWC_EYES, UI_MENU_ZGWC_NAILS};
    static char number[256][4];
    const char *numbers[256];
    for (int i = 0; i < 256; i++) snprintf(number[i], sizeof number[i], "%d", i + 1), numbers[i] = number[i];
    const int to = cur;
    for (int k = 0; k < ARMOR_LOOKS; k++) {
        if (!s.most[k]) continue;
        cur = was = s.look[k];
        if (opt_pick_text(look_ids[k], menu_text(looks[k]), numbers, s.most[k] + 1, &cur, menu_text(UI_MENU_ZGWC_DESC)) ||
            cur != was)
            armor_dye_look(k, cur, to);
    }
    if (own && opt_button("##zgwc_shared", UI_MENU_ZGWC_SHARED, UI_MENU_ZGWC_SHARED_DESC)) armor_dye_shared(), scope = 0;
}

static void rows_armor_browser(void) {
    opt_toggle("TOTK_ARMOR_BROWSER", UI_MENU_ARMOR_BROWSER, UI_MENU_ARMOR_BROWSER_DESC);
    if (!cfg_bool("TOTK_ARMOR_BROWSER")) return;
    if (!armor_ready) {
        opt_text(UI_MENU_ARMOR_LOADING, false);
        return;
    }
    static std::string path, expanded, query;
    static std::vector<std::string> pins;
    static bool complete, save_error;
    static int page;
    if (path.empty() && *armor_profile()) {
        path = std::string(armor_profile()) + "/armor-favorites.txt";
        if (FILE *f = fopen(path.c_str(), "r")) {
            char line[128];
            while (fgets(line, sizeof line, f)) {
                line[strcspn(line, "\r\n")] = 0;
                if (*line) pins.emplace_back(line);
            }
            fclose(f);
        }
    }
    char typed[ARMOR_TEXT];
    if (opt_typed_row("##wardrobe_search", UI_MENU_ARMOR_FIND, UI_MENU_ARMOR_FIND_DESC, query.c_str(),
                      " .-_'", typed, sizeof typed)) {
        query = typed;
        page = 0;
    }
    if (!query.empty() && opt_button("##wardrobe_clear", UI_MENU_ARMOR_CLEAR_SEARCH, UI_MENU_ARMOR_FIND_DESC)) {
        query.clear();
        page = 0;
    }
    if (opt_toggle_text("##wardrobe_complete", menu_text(UI_MENU_ARMOR_COMPLETE),
                        menu_text(UI_MENU_ARMOR_COMPLETE_DESC), complete, nullptr)) {
        complete = !complete;
        page = 0;
    }
    auto pinned = [](const std::string &key) { return std::find(pins.begin(), pins.end(), key) != pins.end(); };
    std::vector<int> matches;
    auto needle = wardrobe::fold(query);
    int full = 0;
    for (int i = 0; i < (int)armor_groups.size(); i++) {
        const auto &g = armor_groups[i];
        full += g.complete();
        if ((!complete || g.complete()) && wardrobe::match(g.search, needle) < 10000) matches.push_back(i);
    }
    std::stable_partition(matches.begin(), matches.end(), [&](int i) { return pinned(armor_groups[i].key); });
    static char count[160], number[32];
    snprintf(count, sizeof count, menu_text(UI_MENU_ARMOR_COUNT), catalog.count, catalog.capacity, full, (int)matches.size());
    opt_text_str(count, false);
    if (save_error) opt_text(UI_MENU_ARMOR_ERROR, true);
    constexpr int per_page = 8;
    int pages = ((int)matches.size() + per_page - 1) / per_page;
    if (page >= pages) page = 0;
    if (pages > 1) {
        snprintf(number, sizeof number, "%d / %d", page + 1, pages);
        int action = opt_text_row("##wardrobe_page", menu_text(UI_MENU_ARMOR_PAGE), number, nullptr,
                                  menu_text(UI_MENU_ARMOR_PAGE_DESC), false);
        if (action) page = (page + (action < 0 ? -1 : 1) + pages) % pages;
    }
    static std::string labels[per_page], values[per_page], counts[per_page], details[ARMOR_POUCH_SIZE];
    for (int k = 0; k < per_page && page * per_page + k < (int)matches.size(); k++) {
        int index = matches[page * per_page + k];
        const auto &g = armor_groups[index];
        bool pin = pinned(g.key);
        labels[k] = (pin ? "* " : "") + g.title;
        auto &value = values[k];
        value.clear();
        if (g.key[0] == 's') {
            for (int i : g.best) {
                if (!value.empty()) value += " / ";
                value += i < 0 ? "-" : pieces[i].name;
            }
        }
        counts[k] = "x" + std::to_string(g.items.size());
        char id[48];
        snprintf(id, sizeof id, "##wardrobe_%d", index);
        if (opt_text_row(id, labels[k].c_str(), counts[k].c_str(), value.c_str(),
                         menu_text(UI_MENU_ARMOR_EXPAND), false) == 2)
            expanded = expanded == g.key ? "" : g.key;
        if (expanded != g.key) continue;
        if (opt_toggle_text("##wardrobe_pin", menu_text(UI_MENU_ARMOR_PIN), menu_text(UI_MENU_ARMOR_PIN_DESC), pin, nullptr)) {
            if (pin) pins.erase(std::remove(pins.begin(), pins.end(), g.key), pins.end());
            else pins.push_back(g.key);
            save_error = true;
            if (FILE *f = fopen(path.c_str(), "w")) {
                for (auto &key : pins) fprintf(f, "%s\n", key.c_str());
                bool failed = ferror(f);
                save_error = fclose(f) != 0 || failed;
            }
            if (!pin) page = 0;
        }
        for (int i : g.items) {
            const auto &pc = pieces[i];
            auto &line = details[i];
            line = pc.name;
            for (int j = 1; j < pc.rank && j <= 4; j++) line += "*";
            char buf[96];
            if (pc.defense >= 0) {
                snprintf(buf, sizeof buf, menu_text(UI_MENU_ARMOR_DEFENSE), pc.defense);
                line += std::string(" · ") + buf;
            }
            for (int j = 0; j < pc.nfx; j++) line += std::string(" · ") + armor_fx_text(pc.fx[j], buf, sizeof buf);
            opt_text_str(line.c_str(), false);
        }
    }
}

static void rows_armor_sets(void) {
    opt_toggle("TOTK_ARMOR_SETS", UI_MENU_ARMOR_SETS, UI_MENU_ARMOR_SETS_DESC);
    if (!armor_sets_live()) return;
    static int pick = -1;
    static uint64_t looked;
    // the inventory is read again when the rows come back into view after a while (pieces sold or found meanwhile)
    uint64_t now = plat_now_ns();
    if (now - looked > 2000000000ull) armor_sets_refresh();
    looked = now;
    static ArmorState st;   // ARMOR_SETS sets: kept off the stack
    armor_sets_state(&st);
    const int free_set = armor_sets_free();
    if (free_set >= 0) {
        if (opt_button("##armor_new", UI_MENU_ARMOR_NEW, UI_MENU_ARMOR_NEW_DESC)) {
            armor_sets_save(free_set);
            pick = free_set;
        }
    } else {
        opt_text(UI_MENU_ARMOR_FULL, true);
    }
    // Every saved set on a line of its own: number and name, then its defense, effects and set bonus; the worn one is
    // marked. A picks the set for the rows below, the move buttons reorder (the quick sets are the first ARMOR_QUICK).
    static char label[ARMOR_SETS][ARMOR_TEXT + 16], value[ARMOR_SETS][512], note[ARMOR_SETS][64];
    bool more = false;
    for (int i = 0; i < ARMOR_SETS; i++) {
        const ArmorSetState *ss = &st.sets[i];
        if (i == 0) opt_group(UI_MENU_ARMOR_QUICK_GROUP);
        if (!ss->used) continue;
        if (i >= ARMOR_QUICK && !more) {
            opt_group(UI_MENU_ARMOR_MORE_GROUP);
            more = true;
        }
        char t[ARMOR_TEXT];
        armor_sets_title(&st, i, t, sizeof t);
        snprintf(label[i], sizeof label[i], "%s%d · %s%s", i == pick ? "> " : "", i + 1, t, ss->worn ? "  •" : "");
        armor_summary(ss, value[i], sizeof value[i]);
        int missing = 0;
        for (int p = 0; p < ARMOR_PARTS; p++) missing += ss->set.actor[p][0] && st.known && !ss->owned[p];
        if (missing) snprintf(note[i], sizeof note[i], "%d %s", missing, menu_text(UI_MENU_ARMOR_MISSING));
        char id[32];
        snprintf(id, sizeof id, "##armor_set_%d", i);
        const int r = opt_text_row(id, label[i], value[i], missing ? note[i] : nullptr, menu_text(UI_MENU_ARMOR_PICK_DESC),
                                   true);
        if (r == 2) pick = i;
        if (r == 3 || r == 4) {
            const int step = r == 3 ? -1 : 1;
            armor_sets_move(i, step);
            if (pick == i) pick = i + step;
            else if (pick == i + step) pick = i;
        }
    }
    if (pick < 0 || pick >= ARMOR_SETS || !st.sets[pick].used) return;
    const ArmorSetState *ss = &st.sets[pick];
    {
        char t[ARMOR_TEXT];
        static char head[ARMOR_TEXT + 32];
        armor_sets_title(&st, pick, t, sizeof t);
        snprintf(head, sizeof head, menu_text(UI_MENU_ARMOR_SELECTED), pick + 1, t);
        opt_group_text(head);
    }
    {
        static char lines[ARMOR_PARTS][ARMOR_TEXT * 2];
        for (int p = 0; p < ARMOR_PARTS; p++) {
            if (!ss->set.actor[p][0]) continue;
            ArmorPiece pc;
            armor_piece(ss->set.actor[p], &pc);
            // the upgrade stars as the inventory shows them, in the menu font's letters (it has no star)
            char stars[8] = "";
            for (int r = 1; r < pc.rank && r < 6; r++) strcat(stars, "*");
            snprintf(lines[p], sizeof lines[p], "%s %s%s", pc.name, stars,
                     st.known && !ss->owned[p] ? (std::string("  (") + menu_text(UI_MENU_ARMOR_MISSING) + ")").c_str()
                                               : "");
            opt_text_str(lines[p], st.known && !ss->owned[p]);
        }
    }
    if (opt_button("##armor_wear", UI_MENU_ARMOR_WEAR, UI_MENU_ARMOR_WEAR_DESC)) armor_sets_wear(pick);
    char typed[ARMOR_TEXT], shown[ARMOR_TEXT];
    armor_sets_title(&st, pick, shown, sizeof shown);
    // letters (Shift for capitals), digits, the space bar and a few marks (option_rows.cpp poll_typed_char)
    if (opt_typed_row("##armor_name", UI_MENU_ARMOR_NAME, UI_MENU_ARMOR_NAME_DESC, shown, " .-'", typed, sizeof typed))
        armor_sets_name(pick, typed);
    // Only the situations offered (armor_auto_offered); a set saved with one left out shows Never and keeps its
    // word until the player picks another.
    const UiTextId words[ARMOR_AUTO_COUNT] = {UI_MENU_ARMOR_AUTO_NEVER, UI_MENU_ARMOR_AUTO_DEPTHS, UI_MENU_ARMOR_AUTO_COLD,
                                           UI_MENU_ARMOR_AUTO_HOT, UI_MENU_ARMOR_AUTO_NIGHT};
    const char *when[ARMOR_AUTO_COUNT];
    int which[ARMOR_AUTO_COUNT], shown_n = 0, cur = 0;
    for (int w = 0; w < ARMOR_AUTO_COUNT; w++) {
        if (!armor_auto_offered(w)) continue;
        if (w == ss->set.automatic) cur = shown_n;
        which[shown_n] = w, when[shown_n++] = menu_text(words[w]);
    }
    int was = cur;
    if (opt_pick_text("##armor_auto", menu_text(UI_MENU_ARMOR_AUTO), when, shown_n, &cur,
                      menu_text(UI_MENU_ARMOR_AUTO_DESC)) ||
        cur != was)
        armor_sets_auto(pick, which[cur]);
    if (opt_button("##armor_save", UI_MENU_ARMOR_SAVE, UI_MENU_ARMOR_SAVE_DESC)) armor_sets_save(pick);
    if (opt_button("##armor_code", UI_MENU_OUTFIT_CODE, UI_MENU_OUTFIT_SET_CODE_DESC)) outfit_share_set(pick);
    if (opt_button("##armor_clear", UI_MENU_ARMOR_CLEAR, UI_MENU_ARMOR_CLEAR_DESC)) armor_sets_clear(pick);
}

// Gameplay & saves: movement speed, weapon wear and saving (quick save and how many backups are kept). The patch-set tweaks and
// HUD switches live on Quality of life.
static void tab_gameplay(float scale) {
    opt_begin("##gameplay", scale);
    opt_group(UI_MENU_GRP_GAMEPLAY);
    opt_slider("TOTK_WALK_SCALE", UI_MENU_WALK_SCALE, 0.2f, 0.9f, UI_MENU_WALK_SCALE_DESC, 0.01f, "%.2f");
    // Weapon durability (runtime/durability_mult.c): hidden while infinite durability is on, which leaves
    // nothing to slow down, and on a table without the set (1.1.0)
    if (rt_patch_set("durability_mult") >= 0 && !cfg_bool("TOTK_CHEAT_DURABILITY"))
        opt_slider("TOTK_DURABILITY_MULT", UI_MENU_DURABILITY_MULT, 1, 10, UI_MENU_DURABILITY_MULT_DESC, 0.5f,
                   "%g×");   // U+00D7
    if (rt_patch_set("auto_attach") >= 0)   // runtime/auto_attach.c; not on a table without the set (1.1.0)
        opt_toggle("TOTK_AUTO_ATTACH", UI_MENU_AUTO_ATTACH, UI_MENU_AUTO_ATTACH_DESC);
    if (rt_patch_set("armor_sets") >= 0) {   // runtime/fuse_hide.c runs from that set's site
        opt_toggle("TOTK_FUSE_HIDE_WEAPON", UI_MENU_FUSE_HIDE_WEAPON, UI_MENU_FUSE_HIDE_WEAPON_DESC);
        opt_toggle("TOTK_FUSE_HIDE_SHIELD", UI_MENU_FUSE_HIDE_SHIELD, UI_MENU_FUSE_HIDE_SHIELD_DESC);
    }
    opt_group(UI_MENU_GRP_SAVES);
    rows_quicksave();
    opt_slider("TOTK_SAVE_BACKUPS", UI_MENU_SAVE_BACKUPS, 1, 50, UI_MENU_SAVE_BACKUPS_DESC, 1, "%.0f");
    opt_slider("TOTK_SAVE_BOOT_BACKUPS", UI_MENU_SAVE_BOOT_BACKUPS, 0, 50, UI_MENU_SAVE_BOOT_BACKUPS_DESC, 1, "%.0f");
    opt_end();
}

// Quality of life: exploration, building, convenience, visual clutter and individual HUD toggles.
// Teleport (teleport.c): three numbers as the minimap shows them, and the player's named places. Choosing a place fills
// the numbers in; "Teleport" goes to the numbers.
static void rows_teleport(void) {
    if (!teleport_supported()) return;
    opt_group(UI_MENU_GRP_TELEPORT);
    static float at[3];
    static bool filled;
    static int sel;
    static ActionNote saved_note;
    float here[3];
    const bool in_world = teleport_here(here) != 0;
    if (!filled && in_world) {   // Link's own place to start from
        for (int k = 0; k < 3; k++) at[k] = floorf(here[k]);
        filled = true;
    }
    int n = teleport_count();
    if (sel >= n) sel = n ? n - 1 : 0;
    TpPlace cur = {};
    if (n) {
        static std::vector<TpPlace> list;
        list.resize(n);
        std::vector<const char *> names(n);
        for (int i = 0; i < n; i++) {
            if (!teleport_get(i, &list[i])) list[i] = TpPlace{};
            names[i] = list[i].name;
        }
        if (opt_pick_text("##tp_place", menu_text(UI_MENU_TP_PLACE), names.data(), n, &sel, menu_text(UI_MENU_TP_PLACE_DESC))) {
            for (int k = 0; k < 3; k++) at[k] = list[sel].at[k];
            filled = true;
        }
        cur = list[sel];
    }
    opt_slider_text("##tp_east", menu_text(UI_MENU_TP_EAST), &at[0], 0, -6000, 6000, menu_text(UI_MENU_TP_EAST_DESC), 1, "%.0f");
    opt_slider_text("##tp_north", menu_text(UI_MENU_TP_NORTH), &at[1], 0, -6000, 6000, menu_text(UI_MENU_TP_NORTH_DESC), 1, "%.0f");
    opt_slider_text("##tp_height", menu_text(UI_MENU_TP_HEIGHT), &at[2], 0, -3000, 3500, menu_text(UI_MENU_TP_HEIGHT_DESC), 1, "%.0f");
    char shown[64];
    snprintf(shown, sizeof shown, "%.0f / %.0f / %.0f", at[0], at[1], at[2]);
    if (!in_world) opt_disable_next(UI_TELEPORT_NOT_NOW);
    if (opt_button("##tp_go", UI_MENU_TP_GO, UI_MENU_TP_GO_DESC, shown)) teleport_to(at);
    if (!teleport_can_go_back()) opt_disable_next(UI_FREECAM_UNDO_NONE);
    if (opt_button("##tp_back", UI_MENU_TP_BACK, UI_MENU_TP_BACK_DESC)) teleport_back();
    if (!in_world) opt_disable_next(UI_TELEPORT_NOT_NOW);
    if (opt_button("##tp_save", UI_MENU_TP_SAVE, UI_MENU_TP_SAVE_DESC, action_value(saved_note, UI_MENU_CAM_VIEW_SAVED))) {
        int i = in_world ? teleport_add(here, nullptr) : -1;
        if (i >= 0) sel = i, memcpy(at, here, sizeof at);
        action_done(saved_note, i >= 0);
    }
    if (n) {
        char typed[TP_NAME];
        if (opt_typed_row("##tp_name", UI_MENU_TP_NAME, UI_MENU_TP_NAME_DESC, cur.name, OPT_ACCEPT_NAME " .-'", typed, sizeof typed))
            teleport_rename(sel, typed);
        if (opt_button("##tp_delete", UI_MENU_TP_DELETE, UI_MENU_TP_DELETE_DESC, cur.name)) teleport_delete(sel);
    }
}
static const UiTextId kReadoutLooks[] = {UI_MENU_OFF, UI_MENU_READOUT_BAR, UI_MENU_READOUT_NUMBER, UI_MENU_READOUT_BOTH};

static void tab_qol(float scale) {
    opt_begin("##qol", scale);

    opt_group(UI_MENU_GRP_QOL_EXPLORATION);
    // Descend's set stays off whatever the setting says when mods.c could not run it (mods_descend_state): the row
    // shows that, greyed, with the reason (the mod that replaces it, by name), instead of an "on" that does nothing
    const char *by = "";
    const int descend = mods_descend_state(&by);
    if (descend == 1) {
        opt_toggle("TOTK_DESCEND", UI_MENU_QOL_DESCEND, UI_MENU_QOL_DESCEND_DESC);
    } else {
        char why[512];
        if (descend == 3) snprintf(why, sizeof why, menu_text(UI_MENU_QOL_DESCEND_BY_MOD), by);
        else snprintf(why, sizeof why, "%s", menu_text(descend == 2 ? UI_MENU_QOL_DESCEND_NO_DATA
                                                                     : UI_MENU_QOL_DESCEND_NO_VERSION));
        // Keep the row focusable so mouse and controller users can read the reason in the side pane.
        opt_disable_next_text("");
        opt_toggle_text("##descend_off", menu_text(UI_MENU_QOL_DESCEND), why, false);
    }
    // Map travel sets Link down with each version's raycast and matrix calls (runtime/map_travel.c land121, land143)
    if (rt_patch_set("map_travel") >= 0)
        opt_toggle("TOTK_MAP_TRAVEL", UI_MENU_MAP_TRAVEL, UI_MENU_MAP_TRAVEL_DESC);
    opt_toggle("TOTK_QUICK_TRAVEL", UI_MENU_QUICK_TRAVEL, UI_MENU_QUICK_TRAVEL_DESC);
    // ZGW's chests on the game's map (runtime/map_chests.c): only with ZGW on. Until the companion has written the
    // chest list the row stays greyed and says how to get it.
    if (mods_zgw_on()) {
        if (map_chests_available()) {
            opt_toggle("TOTK_MAP_ZGW_CHESTS", UI_MENU_MAP_ZGW_CHESTS, UI_MENU_MAP_ZGW_CHESTS_DESC);
        } else {
            opt_disable_next_text("");
            opt_toggle_text("##zgw_chests_off", menu_text(UI_MENU_MAP_ZGW_CHESTS), menu_text(UI_MENU_MAP_ZGW_CHESTS_NO_LIST), false);
        }
    }

    rows_teleport();

    opt_group(UI_MENU_GRP_QOL_BUILDING);
    opt_toggle("TOTK_ULTRAHAND_PARTS", UI_MENU_QOL_ULTRAHAND, UI_MENU_QOL_ULTRAHAND_DESC);
    if (rt_patch_set("free_autobuild") >= 0)
        opt_toggle("TOTK_FREE_AUTOBUILD", UI_MENU_QOL_FREE_AUTOBUILD, UI_MENU_QOL_FREE_AUTOBUILD_DESC);
    if (rt_patch_set("autobuild_look") >= 0)
        opt_toggle("TOTK_AUTOBUILD_NORMAL_LOOK", UI_MENU_QOL_AUTOBUILD_LOOK, UI_MENU_QOL_AUTOBUILD_LOOK_DESC);
    // The house's save tables get their size at start (dream_home.c), so this never switches in a running world.
    if (dream_home_refused()) {
        opt_disable_next_text("");
        opt_toggle_text("##dream_home_off", menu_text(UI_MENU_DREAM_HOME), menu_text(UI_MENU_DREAM_HOME_REFUSED), false);
    } else if (rt_patch_set("dream_home") >= 0) {
        opt_toggle("TOTK_DREAM_HOME", UI_MENU_DREAM_HOME, UI_MENU_DREAM_HOME_DESC);
    }

    opt_group(UI_MENU_GRP_QOL_CONVENIENCE);
    if (rt_game_version != 143) opt_disable_next(UI_MENU_NATIVE_UNAVAILABLE_DESC);   // the exitbtn set is 1.4.3 only
    opt_toggle("TOTK_EXIT_BUTTONS", UI_MENU_EXIT_BUTTONS, UI_MENU_EXIT_BUTTONS_DESC);

    opt_group(UI_MENU_GRP_QOL_VISUAL_CLUTTER);
    opt_toggle("TOTK_HIDE_DIALOGUE_HINT", UI_MENU_HIDE_DIALOGUE_HINT, UI_MENU_HIDE_DIALOGUE_HINT_DESC);
    opt_toggle("TOTK_HIDE_ITEM_SPARKLE", UI_MENU_HIDE_ITEM_SPARKLE, UI_MENU_HIDE_ITEM_SPARKLE_DESC);

    // single HUD elements (romfs.c layout_edit_overlay), applied to the UI layout archive at the next start
    opt_group(UI_MENU_GRP_HUD_ELEMENTS);
    opt_toggle("TOTK_HUD_HIDE_CLOCK", UI_MENU_HUD_HIDE_CLOCK, UI_MENU_HUD_HIDE_CLOCK_DESC);
    opt_toggle("TOTK_HUD_HIDE_WEATHER", UI_MENU_HUD_HIDE_WEATHER, UI_MENU_HUD_HIDE_WEATHER_DESC);
    opt_toggle("TOTK_HUD_HIDE_MINIMAP", UI_MENU_HUD_HIDE_MINIMAP, UI_MENU_HUD_HIDE_MINIMAP_DESC);
    opt_toggle("TOTK_HUD_HIDE_NOISE", UI_MENU_HUD_HIDE_NOISE, UI_MENU_HUD_HIDE_NOISE_DESC);
    opt_toggle("TOTK_HUD_HIDE_SENSOR", UI_MENU_HUD_HIDE_SENSOR, UI_MENU_HUD_HIDE_SENSOR_DESC);
    opt_toggle("TOTK_HUD_HIDE_HEARTS", UI_MENU_HUD_HIDE_HEARTS, UI_MENU_HUD_HIDE_HEARTS_DESC);
    opt_toggle("TOTK_HUD_HIDE_TEMPERATURE", UI_MENU_HUD_HIDE_TEMPERATURE, UI_MENU_HUD_HIDE_TEMPERATURE_DESC);
    opt_toggle("TOTK_HUD_HIDE_GEAR", UI_MENU_HUD_HIDE_GEAR, UI_MENU_HUD_HIDE_GEAR_DESC);
    opt_toggle("TOTK_HUD_HIDE_ABILITY", UI_MENU_HUD_HIDE_ABILITY, UI_MENU_HUD_HIDE_ABILITY_DESC);

    if (actors_supported()) {   // drawn by ui/game_hud.cpp
        opt_group(UI_MENU_DOCK_GRP_READOUTS);
        opt_choice("TOTK_ENEMY_HEALTH", UI_MENU_ENEMY_HEALTH, kReadoutLooks, 4, UI_MENU_ENEMY_HEALTH_DESC);
        if (strcmp(cfg_value("TOTK_ENEMY_HEALTH"), "0"))
            opt_slider("TOTK_ENEMY_HEALTH_RANGE", UI_MENU_ENEMY_HEALTH_RANGE, 10, 150, UI_MENU_ENEMY_HEALTH_RANGE_DESC, 5, "%.0f m");
        opt_toggle("TOTK_DAMAGE_METER", UI_MENU_DAMAGE_METER, UI_MENU_DAMAGE_METER_DESC);
        opt_choice("TOTK_STAMINA_BAR", UI_MENU_STAMINA_BAR, kReadoutLooks, 4, UI_MENU_STAMINA_BAR_DESC);
        opt_toggle("TOTK_DURABILITY_HUD", UI_MENU_DURABILITY_HUD, UI_MENU_DURABILITY_HUD_DESC);
        opt_toggle("TOTK_ACTOR_WATCHER", UI_MENU_ACTOR_WATCHER, UI_MENU_ACTOR_WATCHER_DESC);
    }

    // popups: the two currencies by patch set (gfx_present.c popup_sets_live), the whole windows by the layout edit
    opt_group(UI_MENU_GRP_PICKUP_POPUPS);
    if (rt_patch_set("hide_rupee_popup") >= 0)
        opt_toggle("TOTK_HIDE_RUPEE_POPUP", UI_MENU_HIDE_RUPEE_POPUP, UI_MENU_HIDE_RUPEE_POPUP_DESC);
    if (rt_patch_set("hide_poe_popup") >= 0)
        opt_toggle("TOTK_HIDE_POE_POPUP", UI_MENU_HIDE_POE_POPUP, UI_MENU_HIDE_POE_POPUP_DESC);
    opt_toggle("TOTK_HUD_HIDE_PICKUP", UI_MENU_HUD_HIDE_PICKUP, UI_MENU_HUD_HIDE_PICKUP_DESC);
    opt_toggle("TOTK_HUD_HIDE_COUNTER", UI_MENU_HUD_HIDE_COUNTER, UI_MENU_HUD_HIDE_COUNTER_DESC);
    opt_end();
}

// Inventory+: every inventory option on one page under one switch (TOTK_INVENTORY_PLUS; cfg.c INVENTORY_MEMBERS reads
// them as off while it is off). The rows keep their own settings, so totk.ini files from before the page still apply.
static void tab_inventory(float scale) {
    opt_begin("##inventory", scale);
    opt_toggle("TOTK_INVENTORY_PLUS", UI_MENU_INVENTORY_PLUS, UI_MENU_INVENTORY_PLUS_DESC);
    if (!cfg_bool("TOTK_INVENTORY_PLUS")) {
        opt_end();
        return;
    }
    if (inv_cam_available()) {
        opt_group(UI_MENU_GRP_INV_CAM);
        opt_toggle("TOTK_INV_CAM", UI_MENU_INV_CAM, UI_MENU_INV_CAM_DESC);
        opt_slider("TOTK_INV_CAM_TRANSITION_MS", UI_MENU_INV_CAM_TRANSITION, 0, 2000, UI_MENU_INV_CAM_TRANSITION_DESC, 50, "%.0f ms");
        opt_slider("TOTK_INV_CAM_HOVER_DELAY", UI_MENU_INV_CAM_HOVER_DELAY, 0, 60, UI_MENU_INV_CAM_HOVER_DELAY_DESC, 1, "%.0f s");
        opt_toggle("TOTK_INV_CAM_AUTO", UI_MENU_INV_CAM_AUTO, UI_MENU_INV_CAM_AUTO_DESC);
        opt_slider("TOTK_INV_CAM_HEAD_ZOOM", UI_MENU_INV_CAM_HEAD_ZOOM, 50, 200, UI_MENU_INV_CAM_ZOOM_DESC, 5, "%.0f %%");
        opt_slider("TOTK_INV_CAM_HEAD_HEIGHT", UI_MENU_INV_CAM_HEAD_HEIGHT, -40, 40, UI_MENU_INV_CAM_HEIGHT_DESC, 1, "%.0f cm");
        opt_slider("TOTK_INV_CAM_BODY_ZOOM", UI_MENU_INV_CAM_BODY_ZOOM, 50, 200, UI_MENU_INV_CAM_ZOOM_DESC, 5, "%.0f %%");
        opt_slider("TOTK_INV_CAM_BODY_HEIGHT", UI_MENU_INV_CAM_BODY_HEIGHT, -40, 40, UI_MENU_INV_CAM_HEIGHT_DESC, 1, "%.0f cm");
        opt_slider("TOTK_INV_CAM_LEGS_ZOOM", UI_MENU_INV_CAM_LEGS_ZOOM, 50, 200, UI_MENU_INV_CAM_ZOOM_DESC, 5, "%.0f %%");
        opt_slider("TOTK_INV_CAM_LEGS_HEIGHT", UI_MENU_INV_CAM_LEGS_HEIGHT, -40, 40, UI_MENU_INV_CAM_HEIGHT_DESC, 1, "%.0f cm");
    }
    if (ui_layout_available()) {
        opt_group(UI_MENU_GRP_UI_LAYOUT);
        const char *vals[LAYOUT_EDIT_NAMES], *names[LAYOUT_EDIT_NAMES];
        int n = layout_edit_names(vals, names, LAYOUT_EDIT_NAMES);
        if (opt_choice_list("TOTK_UI_LAYOUT", UI_MENU_UI_LAYOUT, vals, names, n, UI_MENU_UI_LAYOUT_DESC))
            layout_edit_chosen();
        if (opt_button("##ui_layout_edit", UI_MENU_UI_LAYOUT_EDIT, UI_MENU_UI_LAYOUT_EDIT_DESC)) layout_edit_start();
    }
    opt_group(UI_MENU_GRP_QUICK_SELECT);
    opt_toggle("TOTK_DURABILITY_NUMBERS", UI_MENU_DURABILITY_NUMBERS, UI_MENU_DURABILITY_NUMBERS_DESC);
    opt_toggle("TOTK_FAST_QUICK_MENU", UI_MENU_FAST_QUICK_MENU, UI_MENU_FAST_QUICK_MENU_DESC);
    opt_toggle("TOTK_MUTE_POUCH_FULL_CUE", UI_MENU_MUTE_POUCH_FULL_CUE, UI_MENU_MUTE_POUCH_FULL_CUE_DESC);
    opt_group(UI_MENU_GRP_ARMOR);
    if (rt_patch_set("full_set_bonus") >= 0) {
        static const char *const vals[] = {"0", "star1", "any"};
        const char *names[3] = {menu_text(UI_MENU_FULL_SET_BONUS_GAME), menu_text(UI_MENU_FULL_SET_BONUS_STAR1),
                                menu_text(UI_MENU_FULL_SET_BONUS_ANY)};
        opt_choice_list("TOTK_FULL_SET_BONUS", UI_MENU_FULL_SET_BONUS, vals, names, 3, UI_MENU_FULL_SET_BONUS_DESC);
    }
    if (rt_patch_set("armor_sets") >= 0) {
        if (inv_cam_available()) opt_toggle("TOTK_ARMOR_PREVIEW", UI_MENU_ARMOR_PREVIEW, UI_MENU_ARMOR_PREVIEW_DESC);
        rows_dye();
        rows_armor_browser();
        rows_armor_sets();
    }
    opt_end();
}

// What each row function's rows are about: search takes it as a word for them ("performance" finds the frame rate rows).
static const UiTextId kTabNames[TAB_COUNT] = {
    UI_MENU_TAB_DISPLAY,  UI_MENU_TAB_PERFORMANCE, UI_MENU_TAB_IMAGE,     UI_MENU_TAB_LIGHTING,  UI_MENU_TAB_MATERIALS,
    UI_MENU_TAB_COLOR_HDR, UI_MENU_TAB_LOOKS,     UI_MENU_TAB_SHADERS,
    UI_MENU_TAB_GAMEPLAY, UI_MENU_TAB_ONLINE, UI_MENU_COOP_PAGE_PLAYERS, UI_MENU_COOP_PAGE_TRADING, UI_MENU_COOP_PAGE_CONNECTION,
    UI_MENU_TAB_QOL,      UI_MENU_TAB_INVENTORY,   UI_MENU_TAB_CONTROLS,  UI_MENU_TAB_KEYBINDS,
    UI_MENU_TAB_CAMERA_PHOTO,
    UI_MENU_TAB_MODS,     UI_MENU_TAB_TEXPACKS,    UI_MENU_TAB_AUTOBUILD, UI_MENU_TAB_AMIIBO,    UI_MENU_TAB_ACTORS,
    UI_MENU_TAB_OUTFITS,
    UI_MENU_TAB_CHEATS,
    UI_MENU_TAB_GENERAL,  UI_MENU_TAB_COMPANION,   UI_MENU_TAB_SOUND,     UI_MENU_TAB_ADVANCED};
static int g_tab_request = -1;  // show this page (kDock) at the next layout; -1 none
static int g_focus_page = -1;   // this page's first row takes the cursor once it is shown; -1 none

// ---- Where the player is, and where Back (Esc, B) goes. A jump (a link row, a search result) remembers where it
// came from; choosing a page and stepping pages with Q / E or the shoulders do not, so Back undoes jumps only, and closes the
// menu once there is nothing left to undo. Each page remembers the row it was left on, so stepping back to it lands
// there instead of at its top.
struct NavPlace { int page; char key[64]; char query[96]; };
enum { NAV_DEPTH = 16 };
static NavPlace g_back[NAV_DEPTH];
static int g_back_n;
static bool g_jump;                      // the pending g_tab_request is a jump or a Back: its row is already asked for
static char g_query[96];                 // the search field; its results replace the page while it holds text
static bool g_searching;                 // the results were shown last frame
static bool g_search_focus;              // the field takes the keyboard at the next layout
static bool g_typing;                    // the field had the keyboard last frame: Q / E type into it, Esc clears it

static int g_dock_page;   // the page shown (ui/menu_dock.inc kDock)
static int dock_go(int tab, const char *key);
static UiTextId dock_name(const char *key);

static void nav_push(void) {
    if (g_back_n == NAV_DEPTH) {
        memmove(g_back, g_back + 1, sizeof g_back - sizeof *g_back);
        g_back_n--;
    }
    NavPlace &p = g_back[g_back_n++];
    p.page = g_dock_page;
    snprintf(p.key, sizeof p.key, "%s", opt_focused_key());
    snprintf(p.query, sizeof p.query, "%s", g_searching ? g_query : "");
}

// A row of another page: that page opens with the row under the cursor, and Back returns here.
static void go_to(int tab, const char *key) {
    nav_push();
    g_query[0] = 0;
    g_tab_request = dock_go(tab, key);
    g_jump = true;
    opt_focus_key(key);
}

static bool nav_back(void) {
    if (!g_back_n) return false;
    const NavPlace &p = g_back[--g_back_n];
    snprintf(g_query, sizeof g_query, "%s", p.query);   // a jump from the results returns to them
    g_tab_request = p.page;
    g_jump = true;
    if (p.key[0]) opt_focus_key(p.key);
    return true;
}

// ---- Mods: the mods folder (mods.c) with switches and the load order, then the port's own patches. The folder was
// read at start; the rows change the order and switches for the next start.
static void mods_builtin_rows(void) {
    opt_group(UI_MENU_MODS_BUILTIN);
    opt_toggle("TOTK_REALTIME", UI_MENU_REALTIME, UI_MENU_REALTIME_DESC);
    if (rt_game_version == 143) opt_toggle("TOTK_GARMENT_MOTION", UI_MENU_GARMENT_MOTION, UI_MENU_GARMENT_MOTION_DESC);
    // Loose cloth (runtime/garments.c): the flowing garments drive the same cloth their own way, and a table without the
    // fixed cloth step (1.1.0) has nothing to loosen
    if (rt_patch_set("clothstep") >= 0 && !(rt_game_version == 143 && cfg_bool("TOTK_GARMENT_MOTION")))
        opt_slider("TOTK_CLOTH_LOOSE", UI_MENU_CLOTH_LOOSE, 0, 100, UI_MENU_CLOTH_LOOSE_DESC, 5, "%.0f %%");
    opt_toggle("TOTK_HIGHFPS_FIX", UI_MENU_HIGHFPS_FIX, UI_MENU_HIGHFPS_FIX_DESC);
    opt_toggle("TOTK_CLIMB_FIX", UI_MENU_CLIMB_FIX, UI_MENU_CLIMB_FIX_DESC);
    opt_button("##mods_quickmenu", UI_MENU_MODS_QUICKMENU, UI_MENU_MODS_QUICKMENU_DESC,
               menu_text(romfs_patches_loaded() ? UI_MENU_ON : UI_MENU_OFF));
}

static void tab_mods(float scale) {
    opt_begin("##mods", scale);
    opt_group(UI_MENU_MODS_INSTALLED);
    static uint64_t open_failed;   // plat_now_ns until which the button says it failed
    if (opt_button("##mods_open", UI_MENU_MODS_OPEN, UI_MENU_MODS_OPEN_DESC,
                   plat_now_ns() < open_failed ? menu_text(UI_MENU_ACTION_FAILED) : "")) {
        bool ok = mods_dir()[0] != 0;
        if (ok) plat_file_mkdir_p(mods_dir());
        if (!ok || !plat_open_folder(mods_dir())) open_failed = plat_now_ns() + 3000000000ull;
    }
    opt_toggle("TOTK_MODS_OVERLAY", UI_MENU_MODS_OVERLAY, UI_MENU_MODS_OVERLAY_DESC);
    static std::vector<int> expanded;   // the mods (by id) whose options are listed
    bool mimics_shown = false;
    int n = mods_count();
    if (!n) opt_text(UI_MENU_MODS_NONE);
    const char *after = mods_changed() ? menu_text(UI_MENU_AFTER_RESTART) : nullptr;
    for (int i = 0; i < n; i++) {
        const ModInfo *m = mods_at(i);
        char id[32], desc[4096];
        snprintf(id, sizeof id, "##mod%d", i);
        char over[2048] = "", other[512] = "";
        // what it won or lost to another mod, files, data and code alike (the conflict table, as at start)
        static const UiTextId lost[MOD_PARTS] = {UI_MENU_MODS_OVERRIDDEN, UI_MENU_MODS_DATA_OVERRIDDEN,
                                                 UI_MENU_MODS_CODE_OVERRIDDEN},
                              won[MOD_PARTS] = {UI_MENU_MODS_OVERRIDES_FILES, UI_MENU_MODS_OVERRIDES_DATA,
                                                UI_MENU_MODS_OVERRIDES_CODE};
        for (int c = 0; c < mods_conflict_count(); c++) {
            const ModConflict *e = mods_conflict_at(c);
            bool lose = e->loser == m->id;
            if (!lose && e->winner != m->id) continue;
            const ModInfo *them = mods_by_id(lose ? e->winner : e->loser);
            if (!them) continue;
            size_t at = strlen(over);
            if (at) at += (size_t)snprintf(over + at, sizeof over - at, "\n\n");
            if (at < sizeof over)
                snprintf(over + at, sizeof over - at, menu_text(lose ? lost[e->part] : won[e->part]), e->count,
                         them->name);
        }
        if (m->other_version) snprintf(other, sizeof other, menu_text(UI_MENU_MODS_OTHER_VERSION), m->other_version);
        char cheat[256] = "";
        if (m->kind & MOD_CHEATS) {   // its cheats as read at start, or the file they come from
            int count = 0;
            for (int j = 0; j < cheats_count(); j++)
                count += !strcmp(cheats_info(j)->mod, m->name) && cheats_info(j)->kind != CHEAT_HEADING;
            if (count) snprintf(cheat, sizeof cheat, menu_text(UI_MENU_MODS_CHEATS), count);
            else snprintf(cheat, sizeof cheat, menu_text(UI_MENU_MODS_CHEATS_FILE), cheats_file());
        }
        char code[512] = "", problem[768] = "", skipped[512] = "", left[512] = "", plugin[512] = "";
        if (m->plugin_off[0])   // its plugin's start differed from the build (plugin_init.c)
            snprintf(plugin, sizeof plugin, menu_text(UI_MENU_MODS_PLUGIN_OFF), m->plugin_off);
        else if (m->plugin_hooks && m->problem == MOD_OK)
            snprintf(plugin, sizeof plugin, menu_text(UI_MENU_MODS_PLUGIN_ON), m->plugin_hooks);
        else if (m->plugin_note[0] && m->problem != MOD_PLUGIN)   // used without its code: the refusal stays visible
            snprintf(plugin, sizeof plugin, menu_text(UI_MENU_MODS_PLUGIN_REFUSED), m->plugin_file, m->plugin_note);
        if (m->code[0] && m->problem != MOD_PLUGIN)   // used without its code
            snprintf(skipped, sizeof skipped, menu_text(UI_MENU_MODS_CODE_SKIPPED), m->code);
        if (m->unsupported && m->problem != MOD_EXEFS_UNSUPPORTED)
            snprintf(left, sizeof left, menu_text(UI_MENU_MODS_EXEFS_SKIPPED), m->unsupported, m->note);
        if (m->nsets && m->overrides[0])
            snprintf(code, sizeof code, menu_text(UI_MENU_MODS_REPLACES_BUILTIN), m->nsets, m->overrides);
        else if (m->nsets || m->ndata)
            snprintf(code, sizeof code, menu_text(UI_MENU_MODS_EXEFS_ON), m->nsets + m->ndata);
        switch (m->problem) {
        case MOD_EMPTY: snprintf(problem, sizeof problem, "%s", menu_text(UI_MENU_MODS_EMPTY)); break;
        case MOD_PLUGIN:
            if (m->plugin_note[0]) {   // the build refused its plugin, and says why
                int n = snprintf(problem, sizeof problem, menu_text(UI_MENU_MODS_PLUGIN_REFUSED), m->plugin_file,
                                 m->plugin_note);
                if (n >= 0 && n < (int)sizeof problem)
                    snprintf(problem + n, sizeof problem - n, " %s", menu_text(UI_MENU_MODS_PLUGIN_STAYS_OFF));
            } else {
                snprintf(problem, sizeof problem, "%s", menu_text(UI_MENU_MODS_SUBSDK));
            }
            break;
        case MOD_EXEFS_LATER: snprintf(problem, sizeof problem, "%s", menu_text(UI_MENU_MODS_EXEFS_LATER)); break;
        case MOD_EXEFS_UNSUPPORTED:
            snprintf(problem, sizeof problem, menu_text(UI_MENU_MODS_EXEFS_UNSUPPORTED), m->note);
            break;
        case MOD_EXEFS_OTHER: snprintf(problem, sizeof problem, "%s", menu_text(UI_MENU_MODS_EXEFS_OTHER)); break;
        case MOD_BAD_NAME: snprintf(problem, sizeof problem, "%s", menu_text(UI_MENU_MODS_BAD_NAME)); break;
        case MOD_MERGE_LATER: snprintf(problem, sizeof problem, "%s", menu_text(UI_MENU_MODS_MERGE_LATER)); break;
        case MOD_PARTS_LATER: snprintf(problem, sizeof problem, "%s", menu_text(UI_MENU_MODS_PARTS_LATER)); break;
        case MOD_PACKED: snprintf(problem, sizeof problem, "%s", menu_text(UI_MENU_MODS_PACKED)); break;
        default: break;
        }
        int k = snprintf(desc, sizeof desc, menu_text(UI_MENU_MODS_ROW_DESC), m->replaced, m->added);
        const char *parts[] = {over, other, cheat, code, plugin, skipped, left, problem,
                               menu_text(UI_MENU_MODS_MOVE_HINT)};
        for (const char *part : parts)
            if (*part && k >= 0 && k < (int)sizeof desc) k += snprintf(desc + k, sizeof desc - k, "\n\n%s", part);
        const char *note = m->enabled && m->problem != MOD_OK ? menu_text(UI_MENU_MODS_UNUSED) : after;
        int s = opt_text_row(id, m->name, menu_text(m->enabled ? UI_MENU_ON : UI_MENU_OFF), note, desc, true);
        if (s == 2 || s == -1 || s == 1) {
            mods_set_enabled(i, !m->enabled);
            opt_save_soon();
        } else if ((s == 3 && i > 0) || (s == 4 && i + 1 < n)) {
            int to = s == 3 ? i - 1 : i + 1;
            mods_move(i, to - i);
            snprintf(id, sizeof id, "##mod%d", to);
            opt_focus_key(id);   // the cursor follows the mod
            opt_save_soon();
            continue;   // m is the moved mod's neighbour now; its switch row comes next frame
        }
        // A mod's TKMM options fold under one "Configure" row, so a long option list does not push the other mods
        // down; a choice of one in a group says so, the others are switches.
        bool open = std::find(expanded.begin(), expanded.end(), m->id) != expanded.end();
        if (m->option_count) {
            char cid[48], label[160], count[48];
            snprintf(cid, sizeof cid, "##tkconf%d", m->id);
            snprintf(label, sizeof label, "    %s", menu_text(UI_MENU_MODS_CONFIGURE));
            snprintf(count, sizeof count, menu_text(UI_MENU_MODS_OPTION_COUNT), m->option_count);
            int s = opt_text_row(cid, label, count, m->custom_options ? menu_text(UI_MENU_MODS_CUSTOMISED) : nullptr,
                                 menu_text(UI_MENU_MODS_CONFIGURE_DESC), false);
            if (s == 2 || (s == 1 && !open) || (s == -1 && open)) {
                if (open) expanded.erase(std::find(expanded.begin(), expanded.end(), m->id));
                else expanded.push_back(m->id);
                open = !open;
            }
        }
        for (int j = 0; open && j < m->option_count; j++) {
            const ModOption &o = m->options[j];
            char oid[48], label[768];
            snprintf(oid, sizeof oid, "##tkopt%d_%d", m->id, j);
            snprintf(label, sizeof label, "        %s / %s", o.group, o.name);
            const char *value = o.single ? menu_text(o.selected ? UI_MENU_MODS_CHOSEN : UI_MENU_MODS_NOT_CHOSEN) : nullptr;
            if (opt_toggle_text(oid, label, *o.description ? o.description : o.group, o.selected, value) &&
                mods_select_option(i, j))
                opt_save_soon();
        }
        if (open && m->custom_options) {
            char reset[48], label[384];
            snprintf(reset, sizeof reset, "##tkdefaults%d", m->id);
            snprintf(label, sizeof label, "        %s", menu_text(UI_MENU_MODS_RESTORE_DEFAULTS));
            // A or a click only: left and right step other rows, and a stray press must not undo a set of choices
            if (opt_text_row(reset, label, "", nullptr, menu_text(UI_MENU_MODS_RESTORE_DEFAULTS_DESC), false) == 2 &&
                mods_select_option(i, -1))
                opt_save_soon();
        }
        // under a mod with code the port cannot run (a code module, an ExeFS patch file it cannot apply): its switch
        // "use without its code"; mods_without_code = 1 holds it on for every mod
        if (m->code[0] || m->unsupported) {
            char nid[32], label[320];
            snprintf(nid, sizeof nid, "##modnc%d", i);
            snprintf(label, sizeof label, menu_text(UI_MENU_MODS_WITHOUT_CODE), m->name);
            bool all = cfg_bool("TOTK_MODS_WITHOUT_CODE") != 0;
            if (all) opt_disable_next(UI_MENU_MODS_WITHOUT_CODE_ALL);
            if (opt_toggle_text(nid, label, menu_text(UI_MENU_MODS_WITHOUT_CODE_DESC), all || m->no_code) && !all) {
                mods_set_no_code(i, !m->no_code);
                opt_save_soon();
            }
        }
        // under a mod the setup made patches for (mods_patches.c): each patch's switch, the winning one first
        // The texts of the port's own ones, by ModPatch.code
        static const struct { UiTextId label, desc; } code_patch_texts[] = {
            {},
            {UI_MENU_MODS_POSE_WHEEL, UI_MENU_MODS_POSE_WHEEL_DESC},
            {UI_MENU_MODS_POSE_PLAY, UI_MENU_MODS_POSE_PLAY_DESC},
            {UI_MENU_MODS_FACE_PLAY, UI_MENU_MODS_FACE_PLAY_DESC},
            {UI_MENU_MODS_AUTO_GEAR, UI_MENU_MODS_AUTO_GEAR_DESC},
            {UI_MENU_MODS_AUTO_HOOD, UI_MENU_MODS_AUTO_HOOD_DESC},
            {UI_MENU_MODS_IDLE_POSES, UI_MENU_MODS_IDLE_POSES_DESC},
        };
        static_assert(sizeof code_patch_texts / sizeof *code_patch_texts == MOD_PATCH_IDLE_POSES + 1);
        bool zgw = false;
        for (int k = m->patch_count - 1; k >= 0; k--) {
            const ModPatch *p = &m->patches[k];
            char pid[32], label[320];
            snprintf(pid, sizeof pid, "##modpatch%d_%d", i, k);
            snprintf(label, sizeof label, menu_text(UI_MENU_MODS_PATCH), p->code ? menu_text(code_patch_texts[p->code].label) : p->label);
            bool stale = p->state == MOD_PATCH_STALE;
            if (stale) opt_disable_next(UI_MENU_MODS_PATCH_STALE);
            const char *desc = p->desc[0] ? p->desc : menu_text(p->code ? code_patch_texts[p->code].desc : p->cel_off ? UI_MENU_MODS_PATCH_CEL_OFF : UI_MENU_MODS_PATCH_DESC);
            if (opt_toggle_text(pid, label, desc, p->state == MOD_PATCH_ON) && !stale) {
                mods_set_patch(i, k, p->state != MOD_PATCH_ON);
                opt_save_soon();
            }
            zgw = zgw || p->code;
        }
        if (zgw && !mimics_shown) {   // once, also when two mods hold ZGW
            mimics_shown = true;
            static const UiTextId names[] = {UI_MENU_ZGW_MIMICS_NORMAL, UI_MENU_ZGW_MIMICS_FEWER, UI_MENU_ZGW_MIMICS_MORE, UI_MENU_OFF};
            opt_choice("TOTK_ZGW_MIMICS", UI_MENU_ZGW_MIMICS, names, 4, UI_MENU_ZGW_MIMICS_DESC);
        }
    }
    bool rebuild =
        cheats_rebuild_pending() && opt_button("##restart", UI_MENU_CHEATS_REBUILD, UI_MENU_CHEATS_REBUILD_DESC);
    mods_builtin_rows();
    opt_end();
    if (rebuild) {
        restart_rebuild = true;
        ask_popup("##restart_confirm");
    }
}

// The installed packs, each with its switch; a pack that lost files to an ordinary mod says how many and opens that
// mod's row on Mods (the conflict table names the winner there). line and desc: the caller's buffers.
static void rows_texpacks_installed(char *line, char *desc) {
    enum { CAP = 1024 };
    opt_group(UI_MENU_TP_INSTALLED_GROUP);
    int n = 0;
    for (int i = 0; i < mods_count(); i++) {
        const ModInfo *m = mods_at(i);
        if (!m->texture_grow_kib) continue;
        n++;
        char id[32];
        snprintf(id, sizeof id, "##tp%d", m->id);
        snprintf(desc, CAP, menu_text(UI_MENU_TP_PACK_DESC), (unsigned long long)(m->texture_grow_kib >> 10));
        if (opt_toggle_text(id, m->name, desc, m->enabled)) {
            mods_set_enabled(i, !m->enabled);
            opt_save_soon();
        }
        if (m->overridden) {
            char cid[32], count[32], mod_row[32];
            snprintf(cid, sizeof cid, "##tpc%d", m->id);
            snprintf(count, sizeof count, "%u \xE2\x80\xBA", m->overridden);
            snprintf(line, CAP, menu_text(UI_MENU_TP_OVERRIDDEN), m->overridden);
            snprintf(mod_row, sizeof mod_row, "##mod%d", i);
            if (opt_text_row(cid, menu_text(UI_MENU_TP_VIEW_CONFLICT), count, nullptr, line, false) == 2)
                go_to(TAB_MODS, mod_row);
        }
    }
    if (!n) opt_text(UI_MENU_TP_NONE);
    if (mods_changed()) opt_text(UI_MENU_AFTER_RESTART);
}

// The 4K pack's 1440p copy (texpacks.c texpacks_scale_start): the button that makes it, its progress, and once it is
// made, which folder it is. The copy is a new mod, read at the next start; menu_texpacks_frame switches the 4K pack
// off when it is done. hd: the 4K pack; line: the caller's buffer of cap bytes.
static void texpacks_scale_rows(const ModInfo *hd, char *line, size_t cap) {
    char copy[300], state[1024];
    texpacks_copy_name(hd->name, copy, sizeof copy);
    uint64_t done = 0, total = 0;
    TexPacksState st = texpacks_scale_state(state, sizeof state, &done, &total);
    const ModInfo *have = nullptr;
    for (int i = 0; i < mods_count() && !have; i++)
        if (!strcmp(mods_at(i)->name, copy)) have = mods_at(i);
    if (have && st == TEXPACKS_IDLE) {
        snprintf(line, cap, menu_text(UI_MENU_TP_SCALE_HAVE), have->name);
        opt_text_str(line);
        return;
    }
    char value[48] = "";
    if (st == TEXPACKS_UNPACKING && total) snprintf(value, sizeof value, "%llu%%", (unsigned long long)(done * 100 / total));
    else if (st == TEXPACKS_UNPACKING) snprintf(value, sizeof value, "...");
    // Test hook: TOTK_TEXPACK_SCALE=1 presses the button once, the first time this row is drawn (TOTK_MENU_TEST).
    static bool test_scale;
    bool press = !test_scale && getenv("TOTK_TEXPACK_SCALE") && *getenv("TOTK_TEXPACK_SCALE") == '1';
    test_scale = true;
    if ((opt_button("##tp_scale", UI_MENU_TP_SCALE, UI_MENU_TP_SCALE_DESC, value) || press) &&
        st != TEXPACKS_UNPACKING && st != TEXPACKS_DONE)
        texpacks_scale_start(hd->romfs, hd->name);
    line[0] = 0;
    if (st == TEXPACKS_UNPACKING)
        snprintf(line, cap, menu_text(UI_MENU_TP_SCALING), (unsigned long long)done, (unsigned long long)total);
    if (st == TEXPACKS_DONE) snprintf(line, cap, menu_text(UI_MENU_TP_SCALE_DONE), state);
    if (st == TEXPACKS_FAILED) snprintf(line, cap, menu_text(UI_MENU_TP_SCALE_FAILED), state);
    if (line[0]) opt_text_str(line, st == TEXPACKS_FAILED);
}

// ---- Texture packs: the HD texture packs among the mods (texpacks.c), where to get the 4K pack and the import of its
// downloaded archive into the mods folder, and the memory settings a pack leans on. Switches apply at the next start.
static void tab_texpacks(float scale) {
    opt_begin("##texpacks", scale);
    // Test hook: TOTK_TEXPACK_IMPORT=<archive> imports it once, the first time this page is drawn (TOTK_MENU_TEST), as
    // if it had been chosen in the dialog. The environment only.
    static bool test_import;
    if (!test_import) {
        test_import = true;
        const char *t = getenv("TOTK_TEXPACK_IMPORT");
        if (t && *t) texpacks_import_file(t);
    }
    char line[1024], desc[1024], state[512];
    const ModInfo *hd = nullptr;
    int n = 0;
    for (int i = 0; i < mods_count(); i++) {
        const ModInfo *m = mods_at(i);
        if (!m->texture_grow_kib) continue;
        n++;
        if (m->hdpack_4k && (!hd || m->enabled)) hd = m;
    }
    if (n) rows_texpacks_installed(line, desc);
    opt_group(UI_MENU_TP_HD_GROUP);
    if (!hd) {
        opt_text(UI_MENU_TP_HD_MISSING);
    } else {
        snprintf(line, sizeof line, menu_text(hd->enabled ? UI_MENU_TP_HD_ON : UI_MENU_TP_HD_OFF), hd->name,
                 (unsigned long long)(hd->texture_grow_kib >> 10));
        opt_text_str(line);
        texpacks_scale_rows(hd, line, sizeof line);
    }
    if (opt_button("##tp_get", UI_MENU_TP_GET, UI_MENU_TP_GET_DESC)) plat_open_url(TEXPACKS_HD_URL);
    uint64_t secs = 0;
    TexPacksState st = texpacks_import_state(state, sizeof state, &secs);
    line[0] = 0;
    switch (st) {
    case TEXPACKS_PICKING: snprintf(line, sizeof line, "%s", menu_text(UI_MENU_TP_PICKING)); break;
    case TEXPACKS_UNPACKING:
        snprintf(line, sizeof line, menu_text(UI_MENU_TP_UNPACKING), state, (unsigned long long)secs);
        break;
    case TEXPACKS_DONE: snprintf(line, sizeof line, menu_text(UI_MENU_TP_DONE), state); break;
    case TEXPACKS_FAILED: snprintf(line, sizeof line, menu_text(UI_MENU_TP_FAILED), state); break;
    default: break;
    }
    // the row's value stays short (the value column is narrow); the whole state goes on the line under it
    char value[32] = "";
    if (st == TEXPACKS_PICKING) snprintf(value, sizeof value, "...");
    if (st == TEXPACKS_UNPACKING) snprintf(value, sizeof value, "%llu s", (unsigned long long)secs);
    if (opt_button("##tp_import", UI_MENU_TP_IMPORT, UI_MENU_TP_IMPORT_DESC, value))
        texpacks_import_start(menu_text(UI_MENU_TP_TYPE));
    if (line[0]) opt_text_str(line, st == TEXPACKS_FAILED);
    if (!n) rows_texpacks_installed(line, desc);
    static uint64_t open_failed;   // plat_now_ns until which the button says it failed
    if (opt_button("##tp_open", UI_MENU_MODS_OPEN, UI_MENU_MODS_OPEN_DESC,
                   plat_now_ns() < open_failed ? menu_text(UI_MENU_ACTION_FAILED) : "")) {
        bool ok = mods_dir()[0] != 0;
        if (ok) plat_file_mkdir_p(mods_dir());
        if (!ok || !plat_open_folder(mods_dir())) open_failed = plat_now_ns() + 3000000000ull;
    }

    opt_group(UI_MENU_TP_MEMORY_GROUP);
    opt_text(UI_MENU_TP_MEMORY_NOTE);
    // What this start asked of the texture heap against what it got (resolution.c res_tex_heap_status): a pack that
    // gets less than it asks for runs out of room in play, and the game answers with its Blood Moon over and over.
    {
        uint64_t asked = 0, given = 0;
        int why = res_tex_heap_status(&asked, &given);
        if (asked && given >= asked) {
            snprintf(line, sizeof line, menu_text(UI_MENU_TP_HEAP_OK), (unsigned long long)(asked >> 10));
            opt_text_str(line);
        } else if (asked) {
            static const UiTextId reason[] = {UI_MENU_TP_SHORT_BUDGET, UI_MENU_TP_SHORT_BUDGET, UI_MENU_TP_SHORT_SLIDER,
                                              UI_MENU_TP_SHORT_POOL32, UI_MENU_TP_SHORT_LIMIT,
                                              UI_MENU_TP_SHORT_MEMORY};
            snprintf(line, sizeof line, menu_text(UI_MENU_TP_HEAP_SHORT), (unsigned long long)(given >> 10),
                     (unsigned long long)(asked >> 10), (unsigned long long)((asked - given) >> 10));
            opt_text_str(line, true);
            opt_text(reason[why >= 0 && why < 6 ? why : RES_TEX_BUDGET]);
        }
        if (res_tex_heap_low_memory()) opt_text(UI_MENU_TP_LOW_MEMORY);   // heap_guard.c: packs keep their room
        uint64_t used = 0, peak = 0, size = 0;
        if (heap_meter_tex(&used, &peak, &size)) {
            snprintf(line, sizeof line, menu_text(UI_MENU_TP_HEAP_USE), (unsigned long long)(used >> 20),
                     (unsigned long long)(size >> 20), (unsigned long long)(peak >> 20));
            opt_text_str(line);
        }
    }
    opt_slider("TOTK_TEX_HEAP_EXTRA_MB", UI_MENU_TP_HEAP, 0, 16384, UI_MENU_TP_HEAP_DESC, 128, "%.0f MiB");
    static const UiTextId astc_bc[] = {UI_MENU_AUTO, UI_MENU_OFF, UI_MENU_ON};   // unset, 0, 1
    opt_choice("TOTK_ASTC_BC", UI_MENU_ASTC_BC, astc_bc, 3, UI_MENU_ASTC_BC_DESC);
    opt_end();
}

// One row function's rows. The pages draw theirs from it; the search index runs them all while opt_capture collects rows.
static void draw_page(int tab, float scale) {
    switch (tab) {
    case TAB_DISPLAY: tab_display(scale); break;
    case TAB_PERFORMANCE: tab_performance(scale); break;
    case TAB_IMAGE: tab_image(scale); break;
    case TAB_LIGHTING: tab_lighting(scale); break;
    case TAB_MATERIALS: tab_materials(scale); break;
    case TAB_COLOR: tab_color(scale); break;
    case TAB_LOOKS: tab_looks(scale); break;
    case TAB_SHADERS: tab_shaders(scale); break;
    case TAB_GAMEPLAY: tab_gameplay(scale); break;
    case TAB_ONLINE: coop_menu_tab(scale); break;   // ui/coop_menu.cpp, as the next three
    case TAB_PLAYERS: coop_menu_players(scale); break;
    case TAB_TRADE: coop_menu_trade(scale); break;
    case TAB_CONNECTION: coop_menu_connection(scale); break;
    case TAB_QOL: tab_qol(scale); break;
    case TAB_INVENTORY: tab_inventory(scale); break;
    case TAB_CONTROLS: tab_controls(scale); break;
    case TAB_KEYBINDS: tab_keybinds(scale); break;
    case TAB_CAMERA: tab_camera(scale); break;
    case TAB_MODS: tab_mods(scale); break;
    case TAB_TEXPACKS: tab_texpacks(scale); break;
    case TAB_AUTOBUILD: tab_autobuild(scale); break;
    case TAB_OUTFITS: tab_outfits(scale); break;
    case TAB_AMIIBO: tab_amiibo(scale); break;
    case TAB_ACTORS: tab_actors(scale); break;
    case TAB_CHEATS:
        if (tab_cheats(scale)) {
            restart_rebuild = true;
            ask_popup("##restart_confirm");
        }
        break;
    case TAB_GENERAL: tab_general(scale); break;
    case TAB_COMPANION: tab_companion(scale); break;
    case TAB_SOUND: tab_sound(scale); break;
    case TAB_ADVANCED: tab_advanced(scale); break;
    }
}

// ---- Find a setting: every page's rows as they would be drawn now (opt_capture), scored against the typed words
// (ui/menu_search.cpp). A row a setting hides until another is set (the DLSS rows behind the upscaler, the HDR
// brightness behind HDR) is found when it shows. The index is rebuilt while the field holds text, twice a second, so
// the values shown stay current.
struct SearchEntry { int tab; std::string key, label, group, desc, value, note; };
static std::vector<SearchEntry> g_index;
static int g_index_tab;

static void index_row(void *, const char *key, const char *label, const char *desc, const char *group,
                      const char *value, const char *disabled) {
    if (!label || !*label) return;
    while (*label == ' ') label++;   // the indent of option rows under their mod
    g_index.push_back({g_index_tab, key, label, group ? group : "", desc ? desc : "", value ? value : "",
                       disabled ? disabled : ""});
}

static void search_index(float scale) {
    g_index.clear();
    // drawn far outside the screen, with no input and no background: the pages' own ImGui calls need a window
    ImGui::SetNextWindowPos(ImVec2(-100000.0f, -100000.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(1200.0f, 800.0f), ImGuiCond_Always);
    ImGui::Begin("##search_index", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                     ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoBringToFrontOnFocus |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground);
    opt_capture(index_row, nullptr);
    for (int t = 0; t < TAB_COUNT; t++) {
        // their own panes (ui/amiibo_page.cpp, ui/autobuild_page.cpp, ui/actor_page.cpp), not option rows
        if (t == TAB_AMIIBO || t == TAB_AUTOBUILD || t == TAB_ACTORS) continue;
        g_index_tab = t;
        draw_page(t, scale);
    }
    opt_capture(nullptr, nullptr);
    ImGui::End();
}

struct SearchHit { int score; int index; };

static std::vector<SearchHit> search_hits(void) {
    std::vector<SearchHit> hits;
    for (int i = 0; i < (int)g_index.size(); i++) {
        const SearchEntry &e = g_index[i];
        std::string aliases = search_aliases(e.key.c_str());
        if (UiTextId name = dock_name(e.key.c_str()); name != UI_TEXT_COUNT) aliases += std::string(" ") + menu_text(name);
        int s = search_score(g_query, e.label.c_str(), aliases.c_str(), e.key.c_str(), e.group.c_str(),
                             menu_text(kTabNames[e.tab]), e.desc.c_str());
        if (s) hits.push_back({s, i});
    }
    std::stable_sort(hits.begin(), hits.end(), [](const SearchHit &a, const SearchHit &b) { return a.score > b.score; });
    if (hits.size() > 60) hits.resize(60);
    return hits;
}

// The confirmation of "Quit game", over the menu.
static void quit_confirm(float scale) {
    const ImGuiStyle &st = ImGui::GetStyle();
    const bool light_ui = style_is_light(st), rk_ui = g_style_theme == MENU_THEME_RK;
    const char *cont = menu_text(UI_MENU_CONTINUE), *quit = menu_text(UI_MENU_QUIT);
    const ImVec4 danger_bg = rk_ui ? pal_col(0x2F1B0F) : light_ui ? ImVec4(0.86f, 0.76f, 0.74f, 1) : ImVec4(0.15f, 0.10f, 0.10f, 1);
    const ImVec4 danger_txt = rk_ui ? pal_col(0xFFFFFF) : light_ui ? ImVec4(0.48f, 0.12f, 0.10f, 1) : ImVec4(0.88f, 0.62f, 0.56f, 1);
    // Like the other confirmations: the safe choice first with the cursor on it, Esc / B cancel.
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("##quit_confirm", nullptr,
                               ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted(menu_text(UI_MENU_QUIT_CONFIRM));
        ImGui::Spacing();
        bool close = ImGui::Button(cont, ImVec2(150 * scale, 0));
        if (ImGui::IsWindowAppearing()) ImGui::SetItemDefaultFocus();
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Button, danger_bg);
        ImGui::PushStyleColor(ImGuiCol_Text, danger_txt);
        if (ImGui::Button(quit, ImVec2(150 * scale, 0))) {
            close = true;
            gfx_window_request_close();
        }
        ImGui::PopStyleColor(2);
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false))
            close = true;
        if (close) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

#include "ui/menu_dock.inc"

// How many pages the menu test hook goes through.
static int menu_pages(void) { return (int)kDock.size(); }

// a changed setting still waits for its write to totk.ini (opt_save_tick) or for its folders to start (folders_tick)
static int g_save_pending;

// When a 1440p copy of the 4K pack is done (texpacks.c scale_main), the 4K pack is switched off once and totk.ini
// written, so the two do not both load at the next start (with both on, the 4K pack's files win). Runs on every
// frame, open menu or not: the copy takes a while, and the player may have left the Texture packs tab or closed the
// menu before it ends.
static void menu_texpacks_frame(void) {
    static bool switched;
    if (switched || texpacks_scale_state(nullptr, 0, nullptr, nullptr) != TEXPACKS_DONE) return;
    switched = true;
    for (int i = 0; i < mods_count(); i++) {
        const ModInfo *m = mods_at(i);
        if (m->hdpack_4k && m->enabled) {
            mods_set_enabled(i, 0);
            rt_log("texpacks: %s switched off; its 1440p copy loads at the next start", m->name);
        }
    }
    opt_save_soon();
    g_save_pending = 1;   // closed menu: written on the next frame; open: by opt_save_tick
}

// ---- the performance overlay (TOTK_PERF_OVERLAY), in the top right corner. "fps": the frame rate over the presents of
// the last half second. "full": a panel of perfmon.c's numbers: the machine's load and temperatures, the frame rate and
// frame times with a graph, the render thread's waits and the picture chain. Off, it costs a cfg_version load per present.
static unsigned g_perf_ver = ~0u;
static int g_perf_mode;                  // 0 off, 1 fps, 2 full
static std::atomic<int> g_perf_save;     // F10 changed the mode: totk.ini is written on the present thread
static uint64_t g_perf_last_ns, g_perf_win_ns, g_perf_max_ns;
static int g_perf_frames;
static char g_perf_text[96];
static float g_perf_bottom;   // where this frame's performance overlay ends (perf_draw), 0 none: the mods list goes under it

// Frame generation shows more pictures than the game draws (vk_backend.c present_pair): the presents a second over the
// last half second while it runs, else 0. The overlay's frame counts stay the frames the game drew. (PR #1089's
// shown_tick, by xellow78-lgtm.)
static double g_shown_fps;

static void shown_tick(uint64_t now) {
    static uint64_t t0, n0;
    uint64_t n = gfx_presents_shown();
    int live = gfx_frame_gen_live();
    if (!live || !t0 || now - t0 > 2000000000ull) {
        t0 = now, n0 = n;
        if (!live) g_shown_fps = 0;
    } else if (now - t0 >= 500000000ull) {
        g_shown_fps = (double)(n - n0) * 1e9 / (double)(now - t0);
        t0 = now, n0 = n;
    }
}

static int perf_mode_of(const char *s) {
    return !strcmp(s, "pipeline") ? 3 : !strcmp(s, "full") ? 2 : !strcmp(s, "fps") ? 1 : 0;
}

extern "C" void menu_perf_cycle(void) {
    static const char *const modes[] = {"off", "fps", "full", "pipeline"};
    cfg_set("TOTK_PERF_OVERLAY", modes[(perf_mode_of(cfg_value("TOTK_PERF_OVERLAY")) + 1) % 4]);
    g_perf_save.store(1);
}

extern "C" void menu_prof_cycle_view(void) {
    static const char *const views[] = {"options", "calls", "both"};
    const char *cur = cfg_value("TOTK_PROFILER_VIEW");
    int idx = !strcmp(cur, "calls") ? 1 : !strcmp(cur, "both") ? 2 : 0;
    cfg_set("TOTK_PROFILER_VIEW", views[(idx + 1) % 3]);
    g_perf_save.store(1);
}

extern "C" void menu_prof_pin_baseline(void) {
    if (vk_prof_has_baseline()) {
        vk_prof_clear_baseline();
        menu_toast(UI_PROF_TOAST_CLEARED, 2200);
    } else {
        vk_prof_pin_baseline();
        menu_toast(UI_PROF_TOAST_PINNED, 2600);
    }
}

extern "C" void menu_prof_export_csv(void) {
    char path[256];
    if (vk_prof_export_csv(path, sizeof path)) menu_toast(UI_PROF_TOAST_EXPORTED, 2800);
    else menu_toast(UI_PROF_TOAST_EXPORT_FAIL, 2800);
}

extern "C" void menu_bench_toggle(void) {
    bench_toggle();
}

// Ctrl+F8 and the Advanced tab's button: the menu closes first, so the report's screenshot shows the game.
extern "C" void menu_problem_report(void) {
    int was_open = menu_is_open();
    if (was_open) set_open(0);
    problem_report_request(was_open);
}

// The device the game renders on, for perfmon's GPU counters (by LUID), NVML (by name) and ADL (by PCI bus, else
// name); once, before full mode.
static void perf_gpu_once(const MenuTarget *t) {
    static bool done;
    if (done) return;
    done = true;
    uint32_t ne = 0;
    vkEnumerateDeviceExtensionProperties(t->phys, NULL, &ne, NULL);
    VkExtensionProperties *ep = (VkExtensionProperties *)calloc(ne ? ne : 1, sizeof *ep);
    bool has_bus = false;
    if (ep && vkEnumerateDeviceExtensionProperties(t->phys, NULL, &ne, ep) >= 0)
        for (uint32_t i = 0; i < ne && !has_bus; i++) has_bus = !strcmp(ep[i].extensionName, VK_EXT_PCI_BUS_INFO_EXTENSION_NAME);
    free(ep);
    VkPhysicalDevicePCIBusInfoPropertiesEXT bus = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PCI_BUS_INFO_PROPERTIES_EXT};
    VkPhysicalDeviceIDProperties id = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES, has_bus ? &bus : nullptr};
    VkPhysicalDeviceProperties2 p2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &id};
    vkGetPhysicalDeviceProperties2(t->phys, &p2);
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(t->phys, &mp);
    uint64_t vram = 0;
    for (uint32_t h = 0; h < mp.memoryHeapCount; h++)
        if (mp.memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) vram += mp.memoryHeaps[h].size;
    perfmon_set_gpu(p2.properties.deviceName, id.deviceLUIDValid ? id.deviceLUID : NULL, has_bus ? (int)bus.pciBus : -1,
                    (float)(vram >> 20));
}

static void perf_tick(uint64_t now, const MenuTarget *t) {
    if (cfg_set_version() != g_perf_ver) {
        g_perf_ver = cfg_set_version();
        int m = perf_mode_of(cfg_value("TOTK_PERF_OVERLAY"));
        if (m != g_perf_mode) {
            g_perf_last_ns = 0, g_perf_text[0] = 0;
            if (m >= 2) perf_gpu_once(t);
            perfmon_mode(m >= 2 ? 2 : m);
            vk_prof_set_enabled(m == 3);
        }
        g_perf_mode = m;
    }
    if (g_perf_mode) shown_tick(now);
    if (g_perf_mode != 1) return;
    uint64_t d = now - g_perf_last_ns;
    if (!g_perf_last_ns || d > 2000000000ull) {   // first frame, or a stall the window should not average in
        g_perf_win_ns = g_perf_max_ns = 0;
        g_perf_frames = 0;
    } else {
        g_perf_win_ns += d;
        g_perf_frames++;
        if (d > g_perf_max_ns) g_perf_max_ns = d;
        if (g_perf_win_ns >= 500000000ull) {
            double drawn = g_perf_frames * 1e9 / g_perf_win_ns;
            if (g_shown_fps > 0) snprintf(g_perf_text, sizeof g_perf_text, menu_text(UI_PERF_LINE_FPS_GEN), drawn, g_shown_fps);
            else snprintf(g_perf_text, sizeof g_perf_text, menu_text(UI_PERF_LINE_FPS), drawn);
            g_perf_win_ns = g_perf_max_ns = 0;
            g_perf_frames = 0;
        }
    }
    g_perf_last_ns = now;
}

// The panel keeps its width while the numbers change: every column is as wide as the widest text it can show, measured
// on samples of 8s (Roboto's digits share one width), and the numbers are right-aligned in it.
struct PerfCol { UiTextId fmt; float sample; };

static float perf_text_w(UiTextId fmt, float v) {
    char b[64];
    snprintf(b, sizeof b, menu_text(fmt), v);
    return ImGui::CalcTextSize(b).x;
}

// A fixed column as wide as the widest of the formats (with their samples) and labels given.
static void perf_column(const char *id, const PerfCol *cols, int n, const UiTextId *labels = nullptr, int nl = 0) {
    float w = ImGui::CalcTextSize(menu_text(UI_MENU_OV_NONE)).x;
    for (int i = 0; i < n; i++) w = fmaxf(w, perf_text_w(cols[i].fmt, cols[i].sample));
    for (int i = 0; i < nl; i++) w = fmaxf(w, ImGui::CalcTextSize(menu_text(labels[i])).x);
    ImGui::TableSetupColumn(id, ImGuiTableColumnFlags_WidthFixed, w);
}

static void perf_right(const char *s, bool dim) {
    float pad = ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(s).x;
    if (pad > 0) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + pad);
    if (dim) ImGui::TextDisabled("%s", s);
    else ImGui::TextUnformatted(s);
}

// One cell of the full panel's table: fmt (a catalog format, one number) with v, or "-" when the machine gives none.
static void perf_cell(UiTextId fmt, float v) {
    ImGui::TableNextColumn();
    if (v < 0) return perf_right(menu_text(UI_MENU_OV_NONE), true);
    char b[64];
    snprintf(b, sizeof b, menu_text(fmt), v);
    perf_right(b, false);
}

static void perf_label(UiTextId label, const ImVec4 &c) {
    ImGui::TableNextColumn();
    ImGui::TextColored(c, "%s", menu_text(label));
}

static float perf_gb(float mb) { return mb < 0 ? -1 : mb / 1024; }

// The picture lines: the window, the game image the present shows and the 3D scene it holds (resolution.c), the
// temporal upscaler that scales the scene (vk_dlaa.c) with its mode, how the present scales the image to the window
// (gfx_present.c, the last present), the frame limit, the presentation mode in use and, with frame generation, the
// pictures shown a second.
static void perf_picture(const MenuTarget *t, const ImVec4 &c) {
    unsigned out[2], scene[2];
    res_sizes(out, scene);
    char v[8][64];
    snprintf(v[0], sizeof v[0], menu_text(UI_MENU_OV_FMT_SIZE), t->width, t->height);
    snprintf(v[1], sizeof v[1], menu_text(UI_MENU_OV_FMT_SIZE), (unsigned)t->image_w, (unsigned)t->image_h);
    snprintf(v[2], sizeof v[2], menu_text(UI_MENU_OV_FMT_SCENE), scene[0], scene[1], scene[0] * 100.0 / out[0]);
    if (t->scaler == 2) {
        int s = cfg_int("TOTK_SHARPNESS");
        snprintf(v[3], sizeof v[3], menu_text(UI_MENU_OV_FMT_FSR), s < 0 ? 0 : s > 100 ? 100 : s);
    } else {
        // FSR enlarges only (vk_fsr_record): an image larger than the window is shrunk by the blit even with FSR selected
        int down = t->scaler == 1 && !strcmp(cfg_value("TOTK_UPSCALER"), "fsr") &&
                   (t->image_w > (int)t->width || t->image_h > (int)t->height);
        snprintf(v[3], sizeof v[3], "%s",
                 menu_text(down ? UI_MENU_OV_SCALE_DOWN : t->scaler ? UI_MENU_OV_SCALE_BILINEAR : UI_MENU_OV_SCALE_NONE));
    }
    double hz = frame_step_limit_hz();
    snprintf(v[4], sizeof v[4], "%s", menu_text(UI_MENU_OV_NONE));
    if (hz > 0) snprintf(v[4], sizeof v[4], menu_text(UI_MENU_OV_FPS), hz);
    const char *pm = present_name(gfx_window_present_mode());
    snprintf(v[5], sizeof v[5], "%s", pm ? pm : menu_text(UI_MENU_OV_NONE));
    // the temporal upscaler that ran (vk_dlaa.c: it ran and has not failed) and its mode, after the scene it scales; the
    // line is left out while none runs, so the overlay without one has the same lines as before the setting existed
    int up = vk_upscaler_running();
    if (up) {
        const char *m = cfg_value("TOTK_DLSS");
        UiTextId mt = !strcmp(m, "quality")             ? UI_MENU_DLSS_QUALITY
                    : !strcmp(m, "balanced")            ? UI_MENU_DLSS_BALANCED
                    : !strcmp(m, "performance")         ? UI_MENU_DLSS_PERFORMANCE
                    : !strcmp(m, "ultra_performance") ? UI_MENU_DLSS_ULTRA
                                                        : UI_MENU_DLSS_DLAA;
        snprintf(v[6], sizeof v[6], "%s, %s",
                 menu_text(up == UPSCALER_TAA    ? UI_MENU_SCENE_UPSCALER_TAA
                           : up == UPSCALER_FSR4 ? UI_MENU_SCENE_UPSCALER_FSR4
                           : up == UPSCALER_FSR3 ? UI_MENU_SCENE_UPSCALER_FSR3
                                                 : UI_MENU_SCENE_UPSCALER_DLSS),
                 menu_text(mt));
    }
    // with frame generation: the pictures shown a second, of which the FPS row above counts the ones the game drew
    if (g_shown_fps > 0) snprintf(v[7], sizeof v[7], menu_text(UI_MENU_OV_FPS), g_shown_fps);
    static const UiTextId labels[8] = {UI_MENU_OV_WINDOW, UI_MENU_OV_OUTPUT,  UI_MENU_OV_SCENE,    UI_MENU_OV_SCALING,
                                       UI_MENU_OV_LIMIT,  UI_MENU_OV_PRESENT, UI_MENU_OV_UPSCALER, UI_MENU_OV_SHOWN};
    int order[8], n = 0;
    order[n++] = 0, order[n++] = 1, order[n++] = 2;
    if (up) order[n++] = 6;
    order[n++] = 3, order[n++] = 4, order[n++] = 5;
    if (g_shown_fps > 0) order[n++] = 7;
    if (!ImGui::BeginTable("##perfp", 2, ImGuiTableFlags_SizingFixedFit)) return;
    float vw = 0;
    for (int i = 0; i < n; i++) vw = fmaxf(vw, ImGui::CalcTextSize(v[order[i]]).x);
    ImGui::TableSetupColumn("##p0", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn("##p1", ImGuiTableColumnFlags_WidthFixed, vw);
    for (int i = 0; i < n; i++) {
        perf_label(labels[order[i]], c);
        ImGui::TableNextColumn();
        perf_right(v[order[i]], false);
    }
    ImGui::EndTable();
}

static void perf_full_draw(const MenuTarget *t, float scale) {
    float w = (float)t->width;
    PerfStats s;
    perfmon_snapshot(&s);
    ImGui::SetNextWindowPos(ImVec2(w - 12 * scale, 12 * scale), ImGuiCond_Always, ImVec2(1, 0));
    ImGui::SetNextWindowBgAlpha(0.55f);
    ImGui::Begin("##perf", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                        ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                                        ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoSavedSettings);
    // under the menu while it is open (the settings stay readable), else over everything
    if (g_open.load(std::memory_order_relaxed)) ImGui::BringWindowToDisplayBack(ImGui::GetCurrentWindow());
    else ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
    ImGui::SetWindowFontScale(0.75f);
    const ImVec4 gpu_c(0.45f, 0.80f, 0.55f, 1), cpu_c(0.40f, 0.65f, 0.95f, 1), ram_c(0.85f, 0.55f, 0.80f, 1),
        fps_c(0.92f, 0.93f, 0.95f, 1), wait_c(0.87f, 0.58f, 0.30f, 1), pic_c(0.58f, 0.68f, 0.92f, 1);
    // the port version and the game update first, so a screenshot in a bug report carries both; formatted once per
    // menu language
    static char ver[96];
    static const char *ver_fmt;
    if (ver_fmt != menu_text(UI_MENU_VERSION)) {
        ver_fmt = menu_text(UI_MENU_VERSION);
        char game[16];
        snprintf(game, sizeof game, "%d.%d.%d", rt_game_version / 100, rt_game_version / 10 % 10, rt_game_version % 10);
        snprintf(ver, sizeof ver, ver_fmt, rt_port_label, game);
    }
    ImGui::TextDisabled("%s", ver);
    if (ImGui::BeginTable("##perft", 4, ImGuiTableFlags_SizingFixedFit)) {
        static const UiTextId labels[] = {UI_MENU_OV_GPU, UI_MENU_OV_VRAM, UI_MENU_OV_CPU, UI_MENU_OV_RAM,
                                          UI_MENU_OV_FPS_LABEL, UI_MENU_OV_FRAME_LABEL};
        static const PerfCol c1[] = {{UI_MENU_OV_FMT_PCT, 100}, {UI_MENU_OV_FMT_GB, 888.8f}, {UI_MENU_OV_FMT_FPS, 888},
                                     {UI_MENU_OV_FRAME_MS, 888.8f}};
        static const PerfCol c2[] = {{UI_MENU_OV_FMT_TEMP, 188}, {UI_MENU_OV_FMT_GB_OF, 888.8f}, {UI_MENU_OV_LOW1, 888},
                                     {UI_MENU_OV_MAX_MS, 8888.8f}};
        static const PerfCol c3[] = {{UI_MENU_OV_FMT_POWER, 888}, {UI_MENU_OV_FMT_MHZ, 8888}, {UI_MENU_OV_GAME_PCT, 100},
                                     {UI_MENU_OV_GAME_GB, 888.8f}, {UI_MENU_OV_LOW01, 888}};
        perf_column("##c0", nullptr, 0, labels, 6);
        perf_column("##c1", c1, 4);
        perf_column("##c2", c2, 4);
        perf_column("##c3", c3, 5);
        perf_label(UI_MENU_OV_GPU, gpu_c);
        perf_cell(UI_MENU_OV_FMT_PCT, s.gpu_pct);
        perf_cell(UI_MENU_OV_FMT_TEMP, s.gpu_temp_c);
        perf_cell(UI_MENU_OV_FMT_POWER, s.gpu_power_w);
        perf_label(UI_MENU_OV_VRAM, gpu_c);
        perf_cell(UI_MENU_OV_FMT_GB, perf_gb(s.vram_used_mb));
        perf_cell(UI_MENU_OV_FMT_GB_OF, perf_gb(s.vram_total_mb));
        perf_cell(UI_MENU_OV_FMT_MHZ, s.gpu_clock_mhz);
        perf_label(UI_MENU_OV_CPU, cpu_c);
        perf_cell(UI_MENU_OV_FMT_PCT, s.cpu_total_pct);
        perf_cell(UI_MENU_OV_FMT_TEMP, s.cpu_temp_c);
        perf_cell(UI_MENU_OV_GAME_PCT, s.cpu_game_pct);
        perf_label(UI_MENU_OV_RAM, ram_c);
        perf_cell(UI_MENU_OV_FMT_GB, perf_gb(s.ram_used_mb));
        perf_cell(UI_MENU_OV_FMT_GB_OF, perf_gb(s.ram_total_mb));
        perf_cell(UI_MENU_OV_GAME_GB, perf_gb(s.ram_game_mb));
        ImGui::TableNextRow(ImGuiTableRowFlags_None, 6 * scale);   // a gap between the machine and the frames
        // the frames: the rate over the last second with the lows over the last ten seconds, then the frame times
        perf_label(UI_MENU_OV_FPS_LABEL, fps_c);
        perf_cell(UI_MENU_OV_FMT_FPS, s.fps);
        perf_cell(UI_MENU_OV_LOW1, s.low1_fps);
        perf_cell(UI_MENU_OV_LOW01, s.low01_fps);
        perf_label(UI_MENU_OV_FRAME_LABEL, fps_c);
        perf_cell(UI_MENU_OV_FRAME_MS, s.frame_ms_avg);
        perf_cell(UI_MENU_OV_MAX_MS, s.frame_ms_max);
        ImGui::TableNextColumn();
        ImGui::EndTable();
    }
    float top = s.frame_ms_max > 40 ? s.frame_ms_max : 40;
    // as wide as the panel the tables size; the plot does not count toward that width, so the panel can still shrink
    ImGuiWindow *win = ImGui::GetCurrentWindow();
    float max_x = win->DC.CursorMaxPos.x;
    ImGui::PlotLines("##ft", s.frame_ms, PERF_HISTORY, 0, nullptr, 0, top, ImVec2(-FLT_MIN, 44 * scale));
    win->DC.CursorMaxPos.x = max_x;
    // per frame, averaged over the last half second; the labels' column stretches, so the numbers end at the panel's
    // right edge, and the table still asks for no more than its widest label and number
    if (ImGui::BeginTable("##perfw", 2, ImGuiTableFlags_SizingFixedFit)) {
        static const PerfCol c1[] = {{UI_MENU_OV_FMT_MS, 888.88f}, {UI_MENU_OV_PER_FRAME, 888.8f}};
        ImGui::TableSetupColumn("##w0", ImGuiTableColumnFlags_WidthStretch);
        perf_column("##w1", c1, 2);
        perf_label(UI_MENU_OV_REPLAY, wait_c);
        perf_cell(UI_MENU_OV_FMT_MS, s.replay_ms);
        perf_label(UI_MENU_OV_GPU_TIME, wait_c);
        perf_cell(UI_MENU_OV_FMT_MS, s.gpu_ms);
        perf_label(UI_MENU_OV_PIPE_WAIT, wait_c);
        perf_cell(UI_MENU_OV_FMT_MS, s.pipe_wait_ms);
        perf_label(UI_MENU_OV_SHADER_WAIT, wait_c);
        perf_cell(UI_MENU_OV_FMT_MS, s.xlate_ms);
        perf_label(UI_MENU_OV_TEX_UPLOADS, wait_c);
        perf_cell(UI_MENU_OV_PER_FRAME, s.tex_uploads);
        ImGui::EndTable();
    }
    perf_picture(t, pic_c);
    if (s.gpu_name[0]) ImGui::TextDisabled("%s", s.gpu_name);
    if (s.cpu_name[0]) ImGui::TextDisabled("%s", s.cpu_name);
    g_perf_bottom = ImGui::GetWindowPos().y + ImGui::GetWindowSize().y;
    ImGui::End();
}

static ImU32 prof_bar_col(float ms) {
    if (ms >= 5.0f) return IM_COL32(235, 78, 72, 225);
    if (ms >= 2.0f) return IM_COL32(242, 158, 56, 225);
    if (ms >= 0.5f) return IM_COL32(238, 212, 74, 225);
    return IM_COL32(102, 208, 122, 225);
}

static ImVec4 prof_group_col(VkProfGroup g) {
    switch (g) {
    case PROF_GRP_GAME:     return ImVec4(0.92f, 0.93f, 0.96f, 1.0f);
    case PROF_GRP_MSAA:     return ImVec4(0.45f, 0.86f, 0.98f, 1.0f);
    case PROF_GRP_HWRT:     return ImVec4(0.99f, 0.80f, 0.34f, 1.0f);
    case PROF_GRP_SCENE:    return ImVec4(0.70f, 0.78f, 0.96f, 1.0f);
    case PROF_GRP_GTAO:     return ImVec4(0.55f, 0.88f, 0.45f, 1.0f);
    case PROF_GRP_SSRT:     return ImVec4(0.42f, 0.74f, 0.98f, 1.0f);
    case PROF_GRP_DOF:      return ImVec4(0.95f, 0.62f, 0.84f, 1.0f);
    case PROF_GRP_COLOR:    return ImVec4(0.84f, 0.62f, 0.98f, 1.0f);
    case PROF_GRP_SMAA:     return ImVec4(0.40f, 0.92f, 0.80f, 1.0f);
    case PROF_GRP_UPSCALER: return ImVec4(0.68f, 0.92f, 0.36f, 1.0f);
    case PROF_GRP_PRESENT:  return ImVec4(0.72f, 0.72f, 0.75f, 1.0f);
    default:                return ImVec4(0.90f, 0.90f, 0.90f, 1.0f);
    }
}

static void prof_draw_bar(float frac, float ms, float width, float height) {
    if (frac < 0.0f) frac = 0.0f;
    if (frac > 1.0f) frac = 1.0f;
    ImVec2 p = ImGui::GetCursorScreenPos();
    p.y += 2.0f;
    ImDrawList *dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, ImVec2(p.x + width, p.y + height), IM_COL32(255, 255, 255, 26), 2.0f);
    float fill = width * frac;
    if (fill > 0.5f)
        dl->AddRectFilled(p, ImVec2(p.x + fill, p.y + height), prof_bar_col(ms), 2.0f);
    ImGui::Dummy(ImVec2(width, height + 3.0f));
}

static void prof_active_opts_line(char *out, size_t cap) {
    out[0] = 0;
    size_t n = 0;
    auto add = [&](const char *fmt, const char *val) {
        if (n + 4 >= cap) return;
        n += (size_t)snprintf(out + n, cap - n, "%s%s%s", n ? "  |  " : "", fmt, val ? val : "");
    };
    const char *msaa = (cfg_value)("TOTK_MSAA");
    if (msaa && strcmp(msaa, "off") != 0) {
        char b[32];
        const char *sh = (cfg_value)("TOTK_MSAA_SHADING");
        snprintf(b, sizeof b, "MSAA %s%s", msaa, (sh && !strcmp(sh, "supersample")) ? " SS" : "");
        add(b, "");
    }
    const char *hwrt = (cfg_value)("TOTK_HWRT");
    if (hwrt && strcmp(hwrt, "off") != 0) add("HWRT ", hwrt);
    const char *gtao = (cfg_value)("TOTK_GTAO_QUALITY");
    if (gtao && strcmp(gtao, "off") != 0) add("XeGTAO ", gtao);
    const char *ssr = (cfg_value)("TOTK_SSR_QUALITY");
    if (ssr && strcmp(ssr, "off") != 0) add("SSR ", ssr);
    const char *ssgi = (cfg_value)("TOTK_SSGI_QUALITY");
    if (ssgi && strcmp(ssgi, "off") != 0) add("SSGI ", ssgi);
    const char *smaa = (cfg_value)("TOTK_SMAA");
    if (smaa && strcmp(smaa, "off") != 0) add("SMAA ", smaa);
    const char *dof = (cfg_value)("TOTK_DOF_ENABLE");
    if (dof && strcmp(dof, "off") != 0) add("DoF ", dof);
    const char *curve = (cfg_value)("TOTK_COLOR_CURVE");
    if (curve && strcmp(curve, "game") != 0) add("Curve ", curve);
    int up = vk_upscaler_running();
    if (up) add(up == UPSCALER_TAA ? "TAA" : up == UPSCALER_FSR4 ? "FSR 4" : up == UPSCALER_FSR3 ? "FSR 3.1" : "DLSS", "");
    if (!n) snprintf(out, cap, "Stock pipeline (no custom FX active)");
}

static void prof_delta_cell(float delta) {
    ImGui::TableNextColumn();
    char b[32];
    snprintf(b, sizeof b, "%+.2f ms", delta);
    ImVec4 col = delta > 0.05f ? ImVec4(0.98f, 0.45f, 0.40f, 1.0f)
               : delta < -0.05f ? ImVec4(0.45f, 0.92f, 0.55f, 1.0f)
                                : ImVec4(0.70f, 0.70f, 0.72f, 1.0f);
    float pad = ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(b).x;
    if (pad > 0) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + pad);
    ImGui::TextColored(col, "%s", b);
}

static void perf_pipeline_draw(const MenuTarget *t, float scale) {
    float w = (float)t->width;
    PerfStats ps;
    perfmon_snapshot(&ps);
    VkProfSnapshot sp;
    vk_prof_snapshot(&sp);

    const char *vw = cfg_value("TOTK_PROFILER_VIEW");
    int show_opts  = !vw || strcmp(vw, "calls") != 0;
    int show_calls = !vw || strcmp(vw, "options") != 0;
    int has_b = sp.has_baseline;

    int active_scopes = 0;
    for (int i = 0; i < PROF_SCOPE_COUNT; i++)
        if (sp.scopes[i].active || (has_b && sp.scopes[i].base_gpu_ms >= 0.005f)) active_scopes++;
    int active_grps = 0;
    for (int g = 0; g < PROF_GRP_COUNT; g++)
        if (sp.groups[g].active || (has_b && sp.groups[g].base_gpu_ms >= 0.005f)) active_grps++;
    int total_rows = (show_opts ? active_grps : 0) + (show_calls ? active_scopes : 0);
    bool compact = (total_rows > 22);
    float fscale = compact ? 0.56f : 0.66f;

    ImGui::SetNextWindowPos(ImVec2(w - 10 * scale, 10 * scale), ImGuiCond_Always, ImVec2(1, 0));
    ImGui::SetNextWindowBgAlpha(0.76f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8 * scale, 6 * scale));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(6 * scale, (compact ? 1.5f : 3.0f) * scale));
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(4 * scale, (compact ? 1.0f : 2.0f) * scale));
    ImGui::Begin("##perf_pipe", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                             ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                                             ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoSavedSettings);
    if (g_open.load(std::memory_order_relaxed)) ImGui::BringWindowToDisplayBack(ImGui::GetCurrentWindow());
    else ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
    ImGui::SetWindowFontScale(fscale);

    // Header: port/game + resolution + active custom options
    unsigned out[2], scene[2];
    res_sizes(out, scene);
    ImGui::TextColored(ImVec4(0.98f, 0.85f, 0.42f, 1.0f), "PIPELINE PROFILER");
    ImGui::SameLine();
    ImGui::TextDisabled("v%s · %d.%d.%d · %ux%u (scene %ux%u)", rt_port_label,
                        rt_game_version / 100, rt_game_version / 10 % 10, rt_game_version % 10,
                        out[0], out[1], scene[0], scene[1]);

    char opts[256];
    prof_active_opts_line(opts, sizeof opts);
    ImGui::TextColored(ImVec4(0.68f, 0.86f, 0.98f, 1.0f), "%s", opts);

    if (!sp.valid) {
        ImGui::TextDisabled("Collecting GPU hardware timestamps...");
        ImGui::End();
        ImGui::PopStyleVar(3);
        return;
    }

    // Top summary row
    float tot = sp.total_gpu_ms > 0.001f ? sp.total_gpu_ms : 0.001f;
    float fx_pct = (sp.custom_fx_ms / tot) * 100.0f;
    float head60 = 16.667f - sp.total_gpu_ms;
    float head120 = 8.333f - sp.total_gpu_ms;
    ImGui::Separator();
    ImGui::Text("FPS: %.1f (%.2f ms)   |   GPU Total: %.2f ms", ps.fps, ps.frame_ms_avg, sp.total_gpu_ms);
    if (has_b) {
        float dt = sp.total_gpu_ms - sp.base_total_gpu_ms;
        ImGui::SameLine();
        ImGui::TextColored(dt > 0.05f ? ImVec4(0.98f, 0.45f, 0.40f, 1.0f) : ImVec4(0.45f, 0.92f, 0.55f, 1.0f),
                           "(%+.2f ms vs pin)", dt);
    }
    ImGui::Text("Base Game: %.2f ms   |   Custom FX: %.2f ms (%.1f%%)   |   Present: %.2f ms",
                sp.base_game_ms, sp.custom_fx_ms, fx_pct, sp.present_ms);
    ImGui::TextColored(head60 >= 0 ? ImVec4(0.45f, 0.92f, 0.55f, 1.0f) : ImVec4(0.98f, 0.45f, 0.40f, 1.0f),
                       "60 FPS Headroom: %+.2f ms", head60);
    ImGui::SameLine();
    ImGui::TextDisabled("|");
    ImGui::SameLine();
    ImGui::TextColored(head120 >= 0 ? ImVec4(0.45f, 0.92f, 0.55f, 1.0f) : ImVec4(0.95f, 0.72f, 0.35f, 1.0f),
                       "120 FPS: %+.2f ms", head120);

    float bar_w = (compact ? 56.0f : 64.0f) * scale;
    float bar_h = (compact ? 6.5f : 8.0f) * scale;

    // Table 1: Per-Option GPU Rollup
    if (show_opts) {
        ImGui::Separator();
        ImGui::TextColored(ImVec4(0.82f, 0.88f, 1.0f, 1.0f), "Per-Option Cost (ms)");
        int ncols = has_b ? 6 : 5;
        if (ImGui::BeginTable("##prof_opts", ncols, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg)) {
            ImGui::TableSetupColumn("Option", ImGuiTableColumnFlags_WidthFixed, 174 * scale);
            ImGui::TableSetupColumn("GPU",    ImGuiTableColumnFlags_WidthFixed, 68 * scale);
            ImGui::TableSetupColumn("Peak",   ImGuiTableColumnFlags_WidthFixed, 64 * scale);
            ImGui::TableSetupColumn("Share",  ImGuiTableColumnFlags_WidthFixed, 46 * scale);
            if (has_b) ImGui::TableSetupColumn("Delta", ImGuiTableColumnFlags_WidthFixed, 68 * scale);
            ImGui::TableSetupColumn("Bar",    ImGuiTableColumnFlags_WidthFixed, bar_w + 4 * scale);
            ImGui::TableHeadersRow();
            for (int g = 0; g < PROF_GRP_COUNT; g++) {
                const VkProfGroupStat &gs = sp.groups[g];
                if (!gs.active && (!has_b || gs.base_gpu_ms < 0.005f)) continue;
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextColored(prof_group_col((VkProfGroup)g), "%s", vk_prof_group_name((VkProfGroup)g));
                char b[32];
                ImGui::TableNextColumn();
                snprintf(b, sizeof b, "%.2f ms", gs.gpu_ms);
                perf_right(b, false);
                ImGui::TableNextColumn();
                snprintf(b, sizeof b, "%.2f ms", gs.gpu_peak_ms);
                perf_right(b, true);
                ImGui::TableNextColumn();
                snprintf(b, sizeof b, "%.1f%%", (gs.gpu_ms / tot) * 100.0f);
                perf_right(b, false);
                if (has_b) prof_delta_cell(gs.gpu_ms - gs.base_gpu_ms);
                ImGui::TableNextColumn();
                prof_draw_bar(gs.gpu_ms / tot, gs.gpu_ms, bar_w, bar_h);
            }
            ImGui::EndTable();
        }
    }

    // Table 2: Per-Call / Pass Hardware Breakdown
    if (show_calls) {
        ImGui::Separator();
        ImGui::TextColored(ImVec4(0.82f, 0.88f, 1.0f, 1.0f), "Per-Call / Pass Breakdown (ms)");
        int ncols = has_b ? 8 : 7;
        if (ImGui::BeginTable("##prof_calls", ncols, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg)) {
            ImGui::TableSetupColumn("Stage / Call", ImGuiTableColumnFlags_WidthFixed, 196 * scale);
            ImGui::TableSetupColumn("GPU",          ImGuiTableColumnFlags_WidthFixed, 64 * scale);
            ImGui::TableSetupColumn("Peak",         ImGuiTableColumnFlags_WidthFixed, 62 * scale);
            ImGui::TableSetupColumn("CPU",          ImGuiTableColumnFlags_WidthFixed, 60 * scale);
            ImGui::TableSetupColumn("Calls",        ImGuiTableColumnFlags_WidthFixed, 58 * scale);
            ImGui::TableSetupColumn("%",            ImGuiTableColumnFlags_WidthFixed, 38 * scale);
            if (has_b) ImGui::TableSetupColumn("Delta", ImGuiTableColumnFlags_WidthFixed, 66 * scale);
            ImGui::TableSetupColumn("Load",         ImGuiTableColumnFlags_WidthFixed, bar_w + 4 * scale);
            ImGui::TableHeadersRow();
            for (int i = 0; i < PROF_SCOPE_COUNT; i++) {
                const VkProfScopeStat &st = sp.scopes[i];
                if (!st.active && (!has_b || st.base_gpu_ms < 0.005f)) continue;
                VkProfGroup grp = vk_prof_scope_group((VkProfScope)i);
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextColored(prof_group_col(grp), "%s", vk_prof_scope_name((VkProfScope)i));
                char b[32];
                ImGui::TableNextColumn();
                snprintf(b, sizeof b, "%.2f ms", st.gpu_ms);
                perf_right(b, false);
                ImGui::TableNextColumn();
                snprintf(b, sizeof b, "%.2f ms", st.gpu_peak_ms);
                perf_right(b, true);
                ImGui::TableNextColumn();
                snprintf(b, sizeof b, "%.2f ms", st.cpu_ms);
                perf_right(b, true);
                ImGui::TableNextColumn();
                if (st.draws >= 10000u)
                    snprintf(b, sizeof b, "%u/%uk", st.calls, st.draws / 1000u);
                else if (st.draws >= 1000u)
                    snprintf(b, sizeof b, "%u/%.1fk", st.calls, (double)st.draws / 1000.0);
                else if (st.draws > st.calls && st.draws > 1)
                    snprintf(b, sizeof b, "%u/%ud", st.calls, st.draws);
                else
                    snprintf(b, sizeof b, "%u", st.calls);
                perf_right(b, true);
                ImGui::TableNextColumn();
                snprintf(b, sizeof b, "%.1f%%", (st.gpu_ms / tot) * 100.0f);
                perf_right(b, false);
                if (has_b) prof_delta_cell(st.gpu_ms - st.base_gpu_ms);
                ImGui::TableNextColumn();
                prof_draw_bar(st.gpu_ms / tot, st.gpu_ms, bar_w, bar_h);
            }
            ImGui::EndTable();
        }
    }

    ImGui::Separator();
    ImGui::TextDisabled("F10: Mode  |  Shift+F10: View (%s)  |  Ctrl+F10: %s  |  Alt+F10: CSV",
                        vw ? vw : "both", has_b ? "Clear Pin" : "Pin Delta");
    g_perf_bottom = ImGui::GetWindowPos().y + ImGui::GetWindowSize().y;
    ImGui::End();
    ImGui::PopStyleVar(3);
}

static void perf_draw(const MenuTarget *t, float scale) {
    g_perf_bottom = 0;
    if (g_perf_mode == 3) return perf_pipeline_draw(t, scale);
    if (g_perf_mode == 2) return perf_full_draw(t, scale);
    float w = (float)t->width;
    if (!g_perf_mode || !g_perf_text[0]) return;
    // with the menu open: under its window
    ImDrawList *dl = g_open.load(std::memory_order_relaxed) ? ImGui::GetBackgroundDrawList() : ImGui::GetForegroundDrawList();
    ImVec2 sz = ImGui::CalcTextSize(g_perf_text);
    float pad = 6 * scale;
    ImVec2 p(w - 12 * scale - sz.x - pad * 2, 12 * scale);   // the top right corner: the game's HUD leaves it empty
    dl->AddRectFilled(p, ImVec2(p.x + sz.x + pad * 2, p.y + sz.y + pad * 2), IM_COL32(0, 0, 0, 150), 4 * scale);
    dl->AddText(ImVec2(p.x + pad, p.y + pad), IM_COL32(255, 255, 255, 235), g_perf_text);
    g_perf_bottom = p.y + sz.y + pad * 2;
}

// ---- a toast: one short line of ui_text at the top centre of the picture, over the game, for a few seconds and fading
// out in its last half second (quick save's "Game saved", quicksave.c). Any thread sets it; the overlay draws it.
static std::atomic<int> g_toast_text{-1};
static std::atomic<uint64_t> g_toast_until{0};
static std::atomic<bool> g_toast_has_value{false};
static std::atomic<double> g_toast_value{0.0};   // formatted into the text when g_toast_has_value (menu_toast_value)
static PlatMutex g_toast_name_lock = PLAT_MUTEX_INIT;
static char g_toast_name[128];                   // formatted into the text when not empty (menu_toast_name)
static void toast_set_name(const char *name) {
    plat_mutex_lock(&g_toast_name_lock);
    snprintf(g_toast_name, sizeof g_toast_name, "%s", name);
    plat_mutex_unlock(&g_toast_name_lock);
}
extern "C" void menu_toast_name(int text, const char *name, int ms) {
    toast_set_name(name);
    g_toast_until.store(plat_now_ns() + (uint64_t)(ms > 0 ? ms : 1) * 1000000ull, std::memory_order_relaxed);
    g_toast_has_value.store(false, std::memory_order_relaxed);
    g_toast_text.store(text, std::memory_order_release);
}
extern "C" void menu_toast(int text, int ms) {
    toast_set_name("");
    g_toast_until.store(plat_now_ns() + (uint64_t)(ms > 0 ? ms : 1) * 1000000ull, std::memory_order_relaxed);
    g_toast_has_value.store(false, std::memory_order_relaxed);
    g_toast_text.store(text, std::memory_order_release);
}
extern "C" void menu_toast_value(int text, double value, int ms) {
    toast_set_name("");
    g_toast_until.store(plat_now_ns() + (uint64_t)(ms > 0 ? ms : 1) * 1000000ull, std::memory_order_relaxed);
    g_toast_value.store(value, std::memory_order_relaxed);
    g_toast_has_value.store(true, std::memory_order_relaxed);
    g_toast_text.store(text, std::memory_order_release);
}

static bool toast_live(void) {
    return g_toast_text.load(std::memory_order_acquire) >= 0 &&
           plat_now_ns() < g_toast_until.load(std::memory_order_relaxed);
}

static void toast_draw(const MenuTarget *t, float scale) {
    int id = g_toast_text.load(std::memory_order_acquire);
    uint64_t now = plat_now_ns(), until = g_toast_until.load(std::memory_order_relaxed);
    if (id < 0 || id >= UI_TEXT_COUNT || now >= until) return;
    double left_ms = (until - now) / 1e6;
    float a = left_ms < 500 ? (float)(left_ms / 500) : 1.0f;
    const char *text = ui_text((UiTextId)id);
    char formatted[256], name[128];
    plat_mutex_lock(&g_toast_name_lock);
    snprintf(name, sizeof name, "%s", g_toast_name);
    plat_mutex_unlock(&g_toast_name_lock);
    if (name[0]) {
        snprintf(formatted, sizeof formatted, text, name);
        text = formatted;
    } else if (g_toast_has_value.load(std::memory_order_relaxed)) {
        snprintf(formatted, sizeof formatted, text, g_toast_value.load(std::memory_order_relaxed));
        text = formatted;
    }
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    ImFont *font = ImGui::GetFont();
    float size = ImGui::GetFontSize() * 1.25f, pad = 10 * scale;
    ImVec2 sz = font->CalcTextSizeA(size, FLT_MAX, 0, text);
    ImVec2 p((t->width - sz.x) / 2 - pad, 48 * scale);   // under the top edge, between the hearts and the corner
    ImVec2 q(p.x + sz.x + 2 * pad, p.y + sz.y + 2 * pad);
    dl->AddRectFilled(p, q, IM_COL32(0, 0, 0, (int)(160 * a)), 6 * scale);
    dl->AddText(font, size, ImVec2(p.x + pad, p.y + pad), IM_COL32(255, 255, 255, (int)(240 * a)), text);
}

// ---- framing help while the free camera flies: the guide lines of TOTK_FREECAM_GUIDES and, with a crop set, the part
// of the picture a photo keeps (screenshot.c), the rest darkened. Never in the photo itself, clean or not.
static bool guides_live(void) {
    if (freecam_state() != FREECAM_MOVE || screenshot_taking()) return false;
    return strcmp(cfg_value("TOTK_FREECAM_GUIDES"), "off") || strcmp(cfg_value("TOTK_SCREENSHOT_CROP"), "off");
}

static void guides_draw(const MenuTarget *t, float scale) {
    if (g_open.load(std::memory_order_relaxed) || !guides_live()) return;
    float r[4] = {0, 0, 1, 1};
    gfx_picture_rect(r);
    int w = (int)(r[2] * t->width + 0.5f), h = (int)(r[3] * t->height + 0.5f), cut[4];
    ImVec2 o(r[0] * t->width, r[1] * t->height);
    ImDrawList *dl = ImGui::GetBackgroundDrawList();
    ImVec2 a = o, b(o.x + w, o.y + h);
    if (screenshot_crop(w, h, cut)) {
        const ImU32 dim = IM_COL32(0, 0, 0, 150);
        a = ImVec2(o.x + cut[0], o.y + cut[1]);
        b = ImVec2(a.x + cut[2], a.y + cut[3]);
        dl->AddRectFilled(o, ImVec2(o.x + w, a.y), dim);
        dl->AddRectFilled(ImVec2(o.x, b.y), ImVec2(o.x + w, o.y + h), dim);
        dl->AddRectFilled(ImVec2(o.x, a.y), ImVec2(a.x, b.y), dim);
        dl->AddRectFilled(ImVec2(b.x, a.y), ImVec2(o.x + w, b.y), dim);
    }
    const char *g = cfg_value("TOTK_FREECAM_GUIDES");
    float at[2] = {0, 0};
    int n = 0;
    if (!strcmp(g, "thirds")) at[0] = 1 / 3.f, at[1] = 2 / 3.f, n = 2;
    else if (!strcmp(g, "golden")) at[0] = 0.381966f, at[1] = 0.618034f, n = 2;
    else if (!strcmp(g, "cross")) at[0] = 0.5f, n = 1;
    // a dark line under each light one: visible over snow and in a cave
    for (int pass = 0; pass < 2; pass++) {
        ImU32 col = pass ? IM_COL32(255, 255, 255, 150) : IM_COL32(0, 0, 0, 110);
        float thick = pass ? scale : 3 * scale;
        for (int i = 0; i < n; i++) {
            float x = a.x + (b.x - a.x) * at[i], y = a.y + (b.y - a.y) * at[i];
            dl->AddLine(ImVec2(x, a.y), ImVec2(x, b.y), col, thick);
            dl->AddLine(ImVec2(a.x, y), ImVec2(b.x, y), col, thick);
        }
    }
}

// ---- the mods list at start (TOTK_MODS_OVERLAY): from the first presented frame through the title screen until
// MODS_OVERLAY_MS of world time after a save loaded (frame_step_world_us), the top right corner lists the switched-on
// mods in load order, top first, so a player sees at once whether a mod took. Timed by the world clock rather than
// from the first frame, so a slow boot cannot use up the time before the title shows. A mod in
// use shows the RomFS files it serves (romfs.c counts, as the Mods tab's rows do); a switched-on mod the scan left off
// (ModInfo.problem, the reason is on its Mods tab row) is listed in amber. Switched-off mods are not listed. It reads
// mods_at every frame it shows, which is the state at start until the menu edits it, and the menu hides it while open.
// Under the performance overlay when that is on, which shares the corner. Fades out in its last second.
enum { MODS_OVERLAY_MS = 10000, MODS_OVERLAY_ROWS = 16 };
static bool g_mods_overlay_done;   // the world clock passed MODS_OVERLAY_MS once: not shown again this run
static bool mods_overlay_live(void) {
    if (g_mods_overlay_done) return false;
    if (frame_step_world_us() >= MODS_OVERLAY_MS * 1000ll) g_mods_overlay_done = true;
    return !g_mods_overlay_done && cfg_bool("TOTK_MODS_OVERLAY");
}

static void mods_overlay_draw(const MenuTarget *t, float scale) {
    if (g_open.load(std::memory_order_relaxed) || !mods_overlay_live()) return;
    int64_t world = frame_step_world_us();
    double left_ms = world < 0 ? MODS_OVERLAY_MS : MODS_OVERLAY_MS - world / 1e3;
    float a = left_ms < 1000 ? (float)(left_ms / 1000) : 1.0f;
    struct Line { char text[320]; char files[32]; bool off; };
    static Line lines[MODS_OVERLAY_ROWS];
    int n = 0, on = 0, rest = 0;
    for (int i = 0; i < mods_count(); i++) {
        const ModInfo *m = mods_at(i);
        if (!m || !m->enabled) continue;
        bool off = m->problem != MOD_OK;
        on += !off;
        if (n == MODS_OVERLAY_ROWS) {
            rest++;
            continue;
        }
        Line &l = lines[n++];
        l.off = off;
        l.files[0] = 0;
        if (off) {
            snprintf(l.text, sizeof l.text, menu_text(UI_MODS_OVERLAY_OFF), m->name);
        } else {
            snprintf(l.text, sizeof l.text, "%s", m->name);
            if (m->replaced + m->added)
                snprintf(l.files, sizeof l.files, menu_text(UI_MODS_OVERLAY_FILES), m->replaced + m->added);
        }
    }
    char title[96], more[64] = "";
    if (on) snprintf(title, sizeof title, menu_text(UI_MODS_OVERLAY_TITLE), on);
    else snprintf(title, sizeof title, "%s", menu_text(UI_MODS_OVERLAY_NONE));
    if (rest) snprintf(more, sizeof more, menu_text(UI_MODS_OVERLAY_MORE), rest);
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    ImFont *font = ImGui::GetFont();
    float size = ImGui::GetFontSize(), big = size * 1.15f, pad = 8 * scale, gap = 14 * scale, step = size + 3 * scale;
    // the panel's width: the title, or the widest name plus its file count in a right-aligned column
    float name_w = 0, files_w = 0;
    for (int i = 0; i < n; i++) {
        float w = font->CalcTextSizeA(size, FLT_MAX, 0, lines[i].text).x;
        name_w = w > name_w ? w : name_w;
        float f = lines[i].files[0] ? font->CalcTextSizeA(size, FLT_MAX, 0, lines[i].files).x : 0;
        files_w = f > files_w ? f : files_w;
    }
    float w = name_w + (files_w > 0 ? gap + files_w : 0);
    float tw = font->CalcTextSizeA(big, FLT_MAX, 0, title).x;
    w = tw > w ? tw : w;
    float h = big + (n ? 4 * scale + n * step : 0) + (rest ? step : 0);
    float top = g_perf_bottom > 0 ? g_perf_bottom + 8 * scale : 12 * scale;
    ImVec2 p((float)t->width - 12 * scale - w - 2 * pad, top);
    dl->AddRectFilled(p, ImVec2(p.x + w + 2 * pad, p.y + h + 2 * pad), IM_COL32(0, 0, 0, (int)(160 * a)), 6 * scale);
    float x = p.x + pad, y = p.y + pad;
    ImU32 white = IM_COL32(255, 255, 255, (int)(240 * a)), dim = IM_COL32(190, 190, 190, (int)(220 * a)),
          amber = IM_COL32(255, 190, 70, (int)(240 * a)),
          green = on ? IM_COL32(120, 220, 120, (int)(240 * a)) : IM_COL32(200, 200, 200, (int)(240 * a));
    dl->AddText(font, big, ImVec2(x, y), green, title);
    y += big + 4 * scale;
    for (int i = 0; i < n; i++, y += step) {
        dl->AddText(font, size, ImVec2(x, y), lines[i].off ? amber : white, lines[i].text);
        if (lines[i].files[0]) {
            float f = font->CalcTextSizeA(size, FLT_MAX, 0, lines[i].files).x;
            dl->AddText(font, size, ImVec2(x + w - f, y), dim, lines[i].files);
        }
    }
    if (rest) dl->AddText(font, size, ImVec2(x, y), dim, more);
}

// ---- the quick-select durability numbers (TOTK_DURABILITY_NUMBERS): the remaining uses of the weapon, bow or shield
// the D-pad strip's cursor rests on, drawn just above the cursor's frame. Hidden while the strip slides and shown again
// once the cursor rests on the next item (menu_cursor.c menu_cursor_strip_hover). The count comes from the
// `durability_numbers` patch set's read hook (runtime/m1_wear.c m1_durability_hover), which the same key switches: the
// equipped item's from its actor, any other item's from GameData. Off draws nothing and the strip stays stock. With
// infinite durability on (TOTK_CHEAT_DURABILITY) the cheat owns the hook's site, so nothing is drawn either. Game
// versions 1.2.1 and 1.4.3: 1.1.0's table has no `durability_numbers` set.
extern "C" int m1_durability_hover(int kind, int offset, uint32_t *count);
extern "C" int menu_cursor_strip_hover(int *kind, int *offset, float *x, float *y);
extern "C" int gfx_picture_rect(float out[4]);   // gfx.h: where the picture sits in the swapchain, as fractions

static bool m1_durability_live(void) {
    return (rt_game_version == 121 || rt_game_version == 143) && cfg_bool("TOTK_DURABILITY_NUMBERS") &&
           !cfg_bool("TOTK_CHEAT_DURABILITY");
}

// Whether the overlay frames must run for the tag: the weapon, bow and shield strips stay open only while D-pad left or
// right is held, so with the menu closed the frames run from the press until 300 ms after the release (the strip's
// closing) and the game's frame path is left alone the rest of the time. When they stop (or the numbers are switched
// off) the hovered-item question is dropped here, since m1_durability_draw no longer runs to drop it.
static bool m1_durability_frames(void) {
    static uint64_t held;
    static bool was;
    bool on = false;
    if (m1_durability_live()) {
        uint64_t now = plat_now_ns();
        if (input_buttons_last() & (1ull << B_LEFT | 1ull << B_RIGHT)) held = now;
        on = held && now - held < 300000000ull;
    }
    if (was && !on) {
        uint32_t unused;
        m1_durability_hover(-1, 0, &unused);
    }
    was = on;
    return on;
}

// The tag's state changed (shown with another number, or hidden): logged under TOTK_M1_DURABILITY_LOG=1 (read once)
static void m1_durability_note(int kind, int offset, long long count) {
    static long long last = -2;
    static int last_kind = -9, last_off = 0, log = -1;
    if (count == last && kind == last_kind && offset == last_off) return;
    last = count, last_kind = kind, last_off = offset;
    if (log < 0) {
        const char *dlg = cfg_get("TOTK_M1_DURABILITY_LOG");
        log = dlg && !strcmp(dlg, "1");
    }
    if (log) rt_log("m1 draw: kind=%d offset=%d count=%lld", kind, offset, count);
}

static void m1_durability_draw(const MenuTarget *t, float scale) {
    uint32_t unused;
    if (!m1_durability_live()) {   // switched off with the strip open: the game thread's lookups stop too
        m1_durability_hover(-1, 0, &unused);
        return;
    }
    int kind = -1, offset = 0;
    float nx, ny;
    uint32_t count = 0;
    // The answer arrives from the game thread's next pad read after the first ask. Closed or sliding stops the lookups.
    int have = 0;
    if (!menu_cursor_strip_hover(&kind, &offset, &nx, &ny)) m1_durability_hover(-1, 0, &count);
    else have = m1_durability_hover(kind, offset, &count);
    if (!have) {
        m1_durability_note(-1, 0, -1);
        return;
    }
    m1_durability_note(kind, offset, count);
    char text[32];
    snprintf(text, sizeof text, "%u", count);
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    ImFont *font = ImGui::GetFont();
    float size = ImGui::GetFontSize(), pad = 4 * scale;
    ImVec2 sz = font->CalcTextSizeA(size, FLT_MAX, 0, text);
    // nx, ny are picture coordinates; the picture may sit letterboxed or pillarboxed in the target (gfx_picture_rect).
    // ny is the icon's top; the cursor's yellow frame reaches about 1 % of the picture height above it, and the box ends
    // a little above that
    float r[4] = {0, 0, 1, 1};
    if (!gfx_picture_rect(r) || r[2] <= 0 || r[3] <= 0) r[0] = r[1] = 0, r[2] = r[3] = 1;
    float ph = r[3] * t->height;
    float x = (r[0] + nx * r[2]) * t->width, y = (r[1] + ny * r[3]) * t->height - 0.022f * ph - (sz.y + 2 * pad);
    ImVec2 p(x - sz.x / 2 - pad, y);
    dl->AddRectFilled(p, ImVec2(p.x + sz.x + pad * 2, p.y + sz.y + pad * 2), IM_COL32(0, 0, 0, 175), 3 * scale);
    dl->AddText(font, size, ImVec2(p.x + pad, p.y + pad), IM_COL32(255, 255, 255, 240), text);
}

// Inventory+'s screens go into a draw list of their own, drawn over the foreground list: a clean photo keeps them and
// leaves the other overlays out (menu_overlay_photo_draw). Emptied at the first use in a frame, as ImGui does with its own.
struct PhotoList { ImDrawList *list; int frame; };
static PhotoList g_inv_list = {nullptr, -1}, g_card_list = {nullptr, -1};   // card: an outfit card's caption, in its photo only
static ImDrawList *photo_draw_list(PhotoList &l) {
    if (!l.list) l.list = IM_NEW(ImDrawList)(ImGui::GetDrawListSharedData());
    if (l.frame != ImGui::GetFrameCount()) {
        l.frame = ImGui::GetFrameCount();
        l.list->_ResetForNewFrame();
        l.list->PushTextureID(ImGui::GetIO().Fonts->TexID);
        l.list->PushClipRectFullScreen();
    }
    return l.list;
}
static ImDrawList *inv_draw_list(void) { return photo_draw_list(g_inv_list); }

// The pin keys and the pinned parts, beside the set rows' hint in the strip under the pouch grid.
static void armor_pins_draw(const MenuTarget *t) {
    const float s = fminf(t->width / 1920.f, t->height / 1080.f);
    const float x = (t->width - 1920*s)*.5f + (inv_armor_tab() ? 352 : 74)*s, y = (t->height - 1080*s)*.5f + 1019*s;
    int here;
    const unsigned pins = armor_preview_pins(&here);
    std::string text = menu_text(here ? UI_MENU_WARDROBE_UNPIN : UI_MENU_WARDROBE_PIN);
    if (pins) {
        static const UiTextId parts[ARMOR_PARTS] = {UI_MENU_WARDROBE_HEAD, UI_MENU_WARDROBE_BODY, UI_MENU_WARDROBE_LEGS};
        text += std::string("      ") + menu_text(UI_MENU_WARDROBE_PINNED);
        const char *sep = " ";
        for (int p = 0; p < ARMOR_PARTS; p++)
            if (pins >> p & 1) text += std::string(sep) + menu_text(parts[p]), sep = ", ";
        text += std::string("      ") + menu_text(UI_MENU_WARDROBE_PIN_EQUIP);
        if (cfg_bool("TOTK_ARMOR_SETS")) text += std::string("      ") + menu_text(UI_MENU_WARDROBE_PIN_SAVE);
        text += std::string("      ") + menu_text(UI_MENU_WARDROBE_PIN_CLEAR);
    }
    ImFont *font = ImGui::GetFont();
    float size = 27*s, w = font->CalcTextSizeA(size, FLT_MAX, 0, text.c_str()).x;
    const float room = (1210 - (inv_armor_tab() ? 352 : 74) - 40)*s;   // the game's own key hints start there
    if (w > room) size *= room/w, w = room;
    auto *dl = inv_draw_list();
    dl->AddRectFilled(ImVec2(x, y), ImVec2(x + w + 40*s, y + 54*s), IM_COL32(16, 29, 34, 255), 12*s);
    dl->AddText(font, size, ImVec2(x + 20*s, y + 12*s), IM_COL32(253, 218, 136, 255), text.c_str());
}

// The grouped view covers the pouch grid and leaves the game's model visible.
static void armor_tab_draw(const MenuTarget *t) {
    if (!inv_armor_tab()) return;
    bool ready = prepare_armor_browser();
    auto *dl = inv_draw_list();
    const float s = fminf(t->width / 1920.f, t->height / 1080.f);
    const float x = (t->width - 1920*s)*.5f, y = (t->height - 1080*s)*.5f;
    auto pos = [&](float a, float b) { return ImVec2(x+a*s, y+b*s); };
    const ImU32 bg = IM_COL32(16, 29, 34, 255), gold = IM_COL32(253, 218, 136, 255);
    const ImU32 white = IM_COL32(242, 244, 230, 255), muted = IM_COL32(158, 182, 180, 255);
    auto label = [&](float a, float b, float fs, ImU32 color, const char *str, float width) {
        ImFont *font = ImGui::GetFont();
        float size = fs*s;
        float w = font->CalcTextSizeA(size, FLT_MAX, 0, str).x;
        if (w > width*s) size *= fmaxf(.68f, width*s/w);
        dl->PushClipRect(pos(a,b), pos(a+width,b+fs+5), true);
        dl->AddText(font, size, pos(a,b), color, str);
        dl->PopClipRect();
    };
    if (!inv_armor_rows()) {
        dl->AddRectFilled(pos(74,1019), pos(340,1073), bg, 12*s);
        label(94,1031,27,gold,menu_text(UI_MENU_WARDROBE_OPEN),230);
        return;
    }
    dl->AddRectFilled(pos(48,124), pos(1000,1010), bg, 24*s);
    static int mode, cursor[4];
    static std::string previous_query;
    int action = inv_armor_action();
    if (action == 3 || action == -3) mode = (mode + (action == 3 ? 1 : 3)) % 4;
    char query[64];
    bool typing = inv_armor_query(query);
    if (typing) action = 0;
    if (previous_query != query) {
        previous_query = query;
        for (int &i : cursor) i = 0;
    }
    const char *tabs[] = {menu_text(UI_MENU_ARMOR_SETS), menu_text(UI_MENU_WARDROBE_HEAD),
                          menu_text(UI_MENU_WARDROBE_BODY), menu_text(UI_MENU_WARDROBE_LEGS)};
    label(76,166,22,muted,"ZL",46);
    for (int i = 0; i < 4; i++) {
        float a = 125 + 200*i;
        if (mode == i) dl->AddRectFilled(pos(a-8,148),pos(a+178,202),IM_COL32(40,78,78,255),10*s);
        label(a+10,161,29,i == mode ? gold : muted,tabs[i],157);
    }
    label(928,166,22,muted,"ZR",55);
    dl->AddRectFilled(pos(0,1010), pos(1920,1080), IM_COL32(16,29,34,255));
    label(80,1031,27,gold,menu_text(UI_MENU_WARDROBE_NAV),1000);
    label(1190,1031,27,gold,menu_text(UI_MENU_WARDROBE_KEYS),675);
    std::string prompt = typing ? std::string(menu_text(UI_MENU_SLOT_FIND)) + query + "_" :
                         *query ? std::string(menu_text(UI_MENU_SLOT_FILTER)) + query : menu_text(UI_MENU_SLOT_SEARCH);
    label(80,952,25,typing ? gold : muted,prompt.c_str(),600);
    label(700,952,23,muted,typing ? menu_text(UI_MENU_SLOT_DONE) : *query ? menu_text(UI_MENU_SLOT_CLEAR) : menu_text(UI_MENU_SLOT_CHANGE),274);
    const char worn_only[ARMOR_PARTS][ARMOR_ACTOR] = {};   // nothing picked: Link keeps his own outfit on
    if (!ready || armor_groups.empty()) {
        armor_preview_rows(worn_only);
        label(80,286,26,muted,ready ? menu_text(UI_MENU_WARDROBE_EMPTY) : menu_text(UI_MENU_WARDROBE_READ),850);
        return;
    }
    int height = (int)icon_pixels.size() / (icon_width * 4);
    VkDescriptorSet atlas = menu_texture(MENU_TEX_ARMOR, t, icon_pixels.data(), icon_width, height, icons_changed);
    icons_changed = false;
    auto draw_icon = [&](int k, float left, float top, float size) {
        if (!atlas || k < 0 || !icon_present[k]) return;
        float u = (k % icon_cols) * ARMOR_ICON, v = (k / icon_cols) * ARMOR_ICON;
        dl->AddImage((ImTextureID)atlas, pos(left,top), pos(left+size,top+size),
                     ImVec2((u+.5f)/icon_width, (v+.5f)/height),
                     ImVec2((u+ARMOR_ICON-.5f)/icon_width, (v+ARMOR_ICON-.5f)/height));
    };
    struct Match { int group, item, score; };
    std::vector<Match> matches;
    auto add = [&](int i, int k, const std::string &text) {
        int score = *query ? wardrobe::match(text,query) : 0;
        if (score < 10000) matches.push_back({i,k,score});
    };
    for (int i = 0; i < (int)armor_groups.size(); i++) {
        const auto &g = armor_groups[i];
        if (!mode) { add(i,-1,g.search); continue; }
        for (int k : g.items) {
            const ArmorPiece &pc = pieces[k];
            if (pc.slot_tag != mode) continue;
            add(i,k,armor_search[k]);
        }
    }
    if (*query) std::stable_sort(matches.begin(),matches.end(),[](Match a, Match b){ return a.score < b.score; });
    int &pick = cursor[mode];
    int n = (int)matches.size(), page = mode ? 4 : 7;
    if (!n) {
        armor_preview_rows(worn_only);
        label(82,315,30,white,menu_text(UI_MENU_SLOT_NONE),850);
        label(82,366,24,muted,menu_text(UI_MENU_SLOT_RESET),850);
        return;
    }
    if (pick >= n) pick = 0;
    if (action == 1 || action == -1) pick = (pick + n + action) % n;
    if (action == 7 || action == -7) pick = std::clamp(pick + (action > 0 ? page : -page), 0, n-1);
    char status[96];
    snprintf(status, sizeof status, menu_text(UI_MENU_WARDROBE_POSITION), catalog.count, catalog.capacity, pick+1, n);
    if (mode) {
        label(82,225,24,muted,status,840);
        int part = mode-1, first = std::clamp(pick-1,0,std::max(0,n-page));
        for (int i = first; i < std::min(n,first+page); i++) {
            int k = matches[i].item;
            const auto &pc = pieces[k];
            bool worn = !strcmp(catalog.worn[part],catalog.actor[k]);
            float top = 270+165*(i-first);
            dl->AddRectFilled(pos(68,top),pos(980,top+154),i == pick ? IM_COL32(40,78,78,255) : IM_COL32(27,45,51,255),12*s);
            if (i == pick) dl->AddRect(pos(68,top),pos(980,top+154),gold,12*s,0,2*s);
            draw_icon(k,85,top+7,140);
            label(258,top+20,32,worn ? gold : white,pc.name,685);
            label(258,top+67,25,muted,armor_groups[matches[i].group].title.c_str(),680);
            char detail[128] = {};
            if (pc.defense >= 0) snprintf(detail,sizeof detail,menu_text(UI_MENU_ARMOR_DEFENSE),pc.defense);
            label(258,top+108,24,white,detail,360);
            if (worn) label(735,top+108,23,gold,menu_text(UI_MENU_SLOT_EQUIPPED),220);
        }
        int k = matches[pick].item;
        ArmorSetState trial = {};
        memcpy(trial.set.actor,catalog.worn,sizeof catalog.worn);
        memcpy(trial.set.actor[part],catalog.actor[k],ARMOR_ACTOR);
        char summary[512];
        armor_summary(&trial,summary,sizeof summary);
        dl->AddRectFilled(pos(1030,720),pos(1860,1010),bg,20*s);
        draw_icon(k,1045,732,256);
        label(1320,751,30,gold,pieces[k].name,505);
        label(1320,806,23,muted,menu_text(UI_MENU_SLOT_TRIAL),505);
        dl->PushClipRect(pos(1318,839),pos(1840,980),true);
        dl->AddText(ImGui::GetFont(),24*s,pos(1320,850),white,summary,nullptr,500*s);
        dl->PopClipRect();
        char one[ARMOR_PARTS][ARMOR_ACTOR] = {};
        memcpy(one[part],catalog.actor[k],ARMOR_ACTOR);
        armor_preview_rows(one);
        if (action == 2) armor_pouch_wear(one);
        return;
    }
    label(85,231,20,muted,status,235);
    const char **slots = tabs+1;
    // Draw the three slot symbols in the same order as the game equipment indices.
    for (int p = 0; p < ARMOR_PARTS; p++) {
        float a = 340+218*p;
        label(a+39,231,23,muted,slots[p],162);
        if (p == ARMOR_HEAD) {
            dl->AddCircleFilled(pos(a+13,242),12*s,gold);
            dl->AddRectFilled(pos(a+5,242),pos(a+21,256),bg,3*s);
            dl->AddRectFilled(pos(a+12,241),pos(a+15,250),gold);
        } else if (p == ARMOR_UPPER) {
            dl->AddRectFilled(pos(a+6,231),pos(a+22,255),gold,2*s);
            dl->AddRectFilled(pos(a,231),pos(a+28,241),gold,3*s);
            dl->AddCircleFilled(pos(a+14,231),5*s,bg);
        } else {
            dl->AddRectFilled(pos(a+3,231),pos(a+25,255),gold,2*s);
            dl->AddTriangleFilled(pos(a+14,239),pos(a+10,256),pos(a+18,256),bg);
        }
    }
    int first = std::max(0, std::min(pick-3, n-7));
    for (int i = first; i < n && i < first+7; i++) {
        const auto &g = armor_groups[matches[i].group];
        float top = 272+94*(i-first);
        dl->AddRectFilled(pos(68,top),pos(982,top+86), i == pick ? IM_COL32(40,78,78,255) : IM_COL32(27,45,51,255),10*s);
        if (i == pick) dl->AddRect(pos(68,top),pos(982,top+86),gold,10*s,0,2*s);
        label(85,top+29,25,i == pick ? gold : white,g.title.c_str(),232);
        for (int p = 0; p < ARMOR_PARTS; p++) {
            int k = g.best[p];
            float left = 340+218*p;
            bool worn = k >= 0 && !strcmp(catalog.worn[p], catalog.actor[k]);
            bool icon = atlas && k >= 0 && icon_present[k];
            if (icon) draw_icon(k,left-6,top+10,66);
            if (worn) dl->AddCircleFilled(pos(left+192,top+58),5*s,gold);
            if (icon) left += 62;
            const char *name = k < 0 ? "-" : wardrobe::piece_label(g, pieces[k].name);
            float room = icon ? 134 : 196;
            ImFont *font = ImGui::GetFont();
            if (font->CalcTextSizeA(16*s, FLT_MAX, 0, name).x > room*s && strchr(name, ' ')) {
                std::string text(name);
                size_t split = text.find(' '), middle = text.size()/2;
                for (size_t j = split; j != std::string::npos; j = text.find(' ', j+1))
                    if (abs((int)j-(int)middle) < abs((int)split-(int)middle)) split = j;
                label(left,top+5,19,worn ? gold : white,text.substr(0,split).c_str(),room);
                label(left,top+27,19,worn ? gold : white,name+split+1,room);
            } else {
                label(left,top+16,22,worn ? gold : k < 0 ? muted : white,name,room);
            }
            if (k >= 0 && pieces[k].defense >= 0) {
                char stat[48];
                snprintf(stat,sizeof stat,menu_text(UI_MENU_ARMOR_DEFENSE),pieces[k].defense);
                label(left,top+51,19,muted,stat,icon ? 119 : 175);
            }
        }
    }
    // The game's description still belongs to the underlying grid cursor.
    ArmorSetState selected = {};
    int verified = 0;
    for (int p = 0; p < ARMOR_PARTS; p++) {
        int k = armor_groups[matches[pick].group].best[p];
        if (k < 0 || pieces[k].slot_tag != p + 1) continue;
        memcpy(selected.set.actor[p], catalog.actor[k], ARMOR_ACTOR);
        verified++;
    }
    armor_preview_rows(selected.set.actor);
    dl->AddRectFilled(pos(1030,720),pos(1860,1010),bg,20*s);
    label(1060,750,33,gold,armor_groups[matches[pick].group].title.c_str(),765);
    char summary[512];
    armor_summary(&selected,summary,sizeof summary);
    label(1060,812,27,white,summary,765);
    label(1060,878,24,muted,verified == 3 ? menu_text(UI_MENU_WARDROBE_ALL) :
          verified ? menu_text(UI_MENU_WARDROBE_PARTIAL) : menu_text(UI_MENU_WARDROBE_GRID),765);
    label(1060,931,24,gold,verified ? menu_text(UI_MENU_WARDROBE_WEAR) : menu_text(UI_MENU_WARDROBE_BACK),765);
    if (action == 2 && verified) armor_pouch_wear(selected.set.actor);
}

// ---- the armor sets' list (armor_sets.c): for ARMOR_SHOW_NS after a set goes on, at the right edge of the picture,
// every saved set with its defense, effects and set bonus; the one Link wears now is lit, and pieces no longer in the
// inventory are named in the warning colour. Only the quick sets (and the worn set): the others are worn from the menu.
#define ARMOR_SHOW_NS 3500000000ull

static bool armor_overlay_live(void) {
    uint64_t at = armor_sets_shown_ns();
    return at && plat_now_ns() - at < ARMOR_SHOW_NS && armor_sets_live();
}

static void armor_overlay_draw(const MenuTarget *t, float scale) {
    if (!armor_overlay_live()) return;
    float age = (float)((plat_now_ns() - armor_sets_shown_ns()) / 1e9), a = age > 3.0f ? (3.5f - age) / 0.5f : 1.0f;
    static ArmorState st;   // ARMOR_SETS sets: kept off the stack
    armor_sets_state(&st);
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    ImFont *font = ImGui::GetFont();
    float size = ImGui::GetFontSize(), small = size * 0.8f, pad = 8 * scale, gap = 4 * scale;
    struct Row { char title[ARMOR_TEXT + 16], detail[512], missing[ARMOR_TEXT * 2]; bool worn; };
    static Row rows[ARMOR_SETS];
    int n = 0;
    float w = 0;
    for (int i = 0; i < ARMOR_SETS; i++) {
        const ArmorSetState *ss = &st.sets[i];
        // the quick sets the key steps through, and the set Link wears when it is one of the others
        if (!ss->used || (i >= ARMOR_QUICK && !ss->worn)) continue;
        Row &r = rows[n++];
        char name[ARMOR_TEXT];
        armor_sets_title(&st, i, name, sizeof name);
        snprintf(r.title, sizeof r.title, "%d  %s", i + 1, name);
        armor_summary(ss, r.detail, sizeof r.detail);
        r.missing[0] = 0;
        for (int p = 0; p < ARMOR_PARTS; p++) {
            if (!ss->set.actor[p][0] || !st.known || ss->owned[p]) continue;
            ArmorPiece pc;
            armor_piece(ss->set.actor[p], &pc);
            size_t len = strlen(r.missing);
            snprintf(r.missing + len, sizeof r.missing - len, "%s%s", len ? ", " : "", pc.name);
        }
        if (r.missing[0]) {
            size_t len = strlen(r.missing);
            snprintf(r.missing + len, sizeof r.missing - len, ": %s", menu_text(UI_MENU_ARMOR_MISSING));
        }
        r.worn = ss->worn;
        w = std::max(w, font->CalcTextSizeA(size, FLT_MAX, 0, r.title).x);
        w = std::max(w, font->CalcTextSizeA(small, FLT_MAX, 0, r.detail).x);
        w = std::max(w, font->CalcTextSizeA(small, FLT_MAX, 0, r.missing).x);
    }
    if (!n) return;
    float h = 0;
    for (int i = 0; i < n; i++) h += size + small + (rows[i].missing[0] ? small : 0) + gap;
    float x = t->width - w - 2 * pad - 24 * scale, y = (t->height - h) / 2;
    dl->AddRectFilled(ImVec2(x - pad, y - pad), ImVec2(x + w + pad, y + h + pad), IM_COL32(0, 0, 0, (int)(170 * a)),
                      6 * scale);
    for (int i = 0; i < n; i++) {
        const Row &r = rows[i];
        ImU32 title = r.worn ? IM_COL32(255, 214, 90, (int)(255 * a)) : IM_COL32(255, 255, 255, (int)(235 * a));
        dl->AddText(font, size, ImVec2(x, y), title, r.title);
        y += size;
        dl->AddText(font, small, ImVec2(x, y), IM_COL32(200, 200, 200, (int)(220 * a)), r.detail);
        y += small;
        if (r.missing[0]) {
            dl->AddText(font, small, ImVec2(x, y), IM_COL32(255, 120, 100, (int)(235 * a)), r.missing);
            y += small;
        }
        y += gap;
    }
}

// ---- Link coordinates (TOTK_COORDS): the live player position in the top left, refreshed five times a second
extern "C" int frame_step_player_pos(float xyz[3]);

static bool coords_live(void) {
    const char *v = cfg_get("TOTK_COORDS");
    return v && strcmp(v, "0");
}

// The map can request the same feed as TOTK_COORDS_FEED without changing that setting. Only the worker touches
// files. The present thread samples the position and publishes it to the worker without waiting.
static std::atomic<bool> g_coords_attached{false};

static struct {
    PlatMutex lock;
    PlatCond wake;
    bool pending;
    bool permanent;
    char text[192];
    size_t len;
} g_coords_feed = {PLAT_MUTEX_INIT, PLAT_COND_INIT, false, false, "", 0};

// installer/companion/api_map.py renew_live writes a fixed version tag and a little-endian Unix millisecond
// timestamp. The game sets the lifetime itself. Stale, future, malformed or missing requests grant no access.
static bool coords_requested(const char *request) {
    if (!request[0] || plat_fs_kind(request) != PLAT_FS_FILE) return false;
    PlatFile *file = plat_file_open_shared(request);
    if (!file) return false;
    uint8_t bytes[17];
    int64_t n = plat_file_pread(file, bytes, sizeof bytes, 0);
    plat_file_close(file);
    if (n != 16 || memcmp(bytes, "TOTKLIV1", 8)) return false;
    uint64_t sent;
    memcpy(&sent, bytes + 8, sizeof sent);
    uint64_t now = plat_unix_time_ns() / 1000000;
    return sent <= now && now - sent < 5000;
}

static void coords_feed_worker(void *) {
    char base[768], feed[1024], local[1024] = {}, request[1100] = {};
#ifdef _WIN32
    bool user_dir = plat_getenv("LOCALAPPDATA", base, sizeof base) != 0;
    snprintf(feed, sizeof feed, "%s\\TotK Recomp\\live-position.json", user_dir ? base : ".");
    if (user_dir) snprintf(local, sizeof local, "%s", feed);
#else
    bool user_dir = plat_getenv("XDG_RUNTIME_DIR", base, sizeof base) != 0;
    snprintf(feed, sizeof feed, "%s/totk-recomp-live-position.json", user_dir ? base : "/tmp");
    // Keep /tmp for older consumers of the manually enabled feed. Another user must not be able to attach
    // through a predictable shared path when the desktop has no XDG runtime directory.
    if (user_dir) snprintf(local, sizeof local, "%s", feed);
    else if (plat_getenv("HOME", base, sizeof base))
        snprintf(local, sizeof local, "%s/.local/state/totk-recomp/live-position.json", base);
#endif
    if (local[0]) snprintf(request, sizeof request, "%s.request", local);
    bool told = false, attached = false;
    const char *last_path = nullptr;
    uint64_t next_check = 0;
    for (;;) {
        uint64_t now = plat_now_ms();
        if (now >= next_check) {
            attached = coords_requested(request);
            g_coords_attached.store(attached, std::memory_order_relaxed);
            next_check = now + 500;
        }
        char buf[192];
        plat_mutex_lock(&g_coords_feed.lock);
        if (!g_coords_feed.pending) {
            plat_cond_wait_ms(&g_coords_feed.wake, &g_coords_feed.lock, (uint32_t)(next_check - now));
            plat_mutex_unlock(&g_coords_feed.lock);
            continue;
        }
        size_t len = g_coords_feed.len;
        bool permanent = g_coords_feed.permanent;
        memcpy(buf, g_coords_feed.text, len);
        g_coords_feed.pending = false;
        plat_mutex_unlock(&g_coords_feed.lock);

        if (!permanent && !attached) continue;
        const char *path = permanent ? feed : local;
        if (path != last_path) {
            char dir[1024];
            snprintf(dir, sizeof dir, "%s", path);
            char *cut = plat_last_sep(dir);
            if (cut) *cut = 0, plat_file_mkdir_p(dir);
            last_path = path;
        }
        if (!plat_file_write_volatile(path, buf, len) && !told) {
            told = true;
            rt_log("coords: cannot write the live position feed %s", path);
        }
    }
}

static void coords_feed_tick(void) {
    static bool started;
    if (!started) {
        started = plat_thread_spawn(coords_feed_worker, nullptr, "coords-feed", 0);
        if (!started) return;
    }
    bool permanent = cfg_bool("TOTK_COORDS_FEED");
    if (!permanent && !g_coords_attached.load(std::memory_order_relaxed)) return;
    static uint64_t last_sample, last_push;
    static float last_xyz[3];
    static int have_last;
    uint64_t now = plat_now_ns();
    if (now - last_sample < 200000000ull) return;   // five times a second, as the overlay
    last_sample = now;
    float xyz[3];
    // No save loaded yet, or one still loading: the Player actor then stands at 0, 0, 0, a point inside the map that
    // the companion app would show as Link's place (frame_rate.c world_clock waits for the load the same way)
    if (!frame_step_player_pos(xyz) || fabsf(xyz[0]) + fabsf(xyz[2]) < 1.0f) return;
    // Skip redundant writes while standing still, keeping a 2-second heartbeat so readers see the feed is live.
    if (have_last && fabsf(xyz[0] - last_xyz[0]) < 0.05f && fabsf(xyz[1] - last_xyz[1]) < 0.05f &&
        fabsf(xyz[2] - last_xyz[2]) < 0.05f && now - last_push < 2000000000ull)
        return;
    char text[192];
    int n = snprintf(text, sizeof text, "{\"version\":1,\"t\":%llu,\"x\":%.1f,\"y\":%.1f,\"z\":%.1f}\n",
                     (unsigned long long)plat_now_ms(), xyz[0], xyz[1], xyz[2]);
    if (n <= 0 || n >= (int)sizeof text) return;
    if (!plat_mutex_trylock(&g_coords_feed.lock)) return;   // never block the present thread
    g_coords_feed.permanent = permanent;
    memcpy(g_coords_feed.text, text, (size_t)n);
    g_coords_feed.len = (size_t)n;
    g_coords_feed.pending = true;
    plat_cond_signal(&g_coords_feed.wake);
    plat_mutex_unlock(&g_coords_feed.lock);
    last_xyz[0] = xyz[0], last_xyz[1] = xyz[1], last_xyz[2] = xyz[2];
    last_push = now;
    have_last = 1;
}

// ZGW's opened chests over the game's map (runtime/map_chests.c). The map's layout is 1920 x 1080 and fills the picture,
// which may sit letterboxed or pillarboxed in the window (gfx_picture_rect). Each chest is our own drawing: a dark
// halo for contrast on any map colour, a brown box, a lighter lid and a gold band and clasp, the same size at any zoom.
static void map_chests_draw(const MenuTarget *t) {
    static MapChestDot dots[512];
    int n = map_chests_dots(dots, (int)(sizeof dots / sizeof *dots));
    if (!n) return;
    float r[4] = {0, 0, 1, 1};
    if (!gfx_picture_rect(r) || r[2] <= 0 || r[3] <= 0) r[0] = r[1] = 0, r[2] = r[3] = 1;
    const float pw = r[2] * t->width, ph = r[3] * t->height, x0 = r[0] * t->width, y0 = r[1] * t->height;
    const float w = 26.f * ph / 1080.f, h = w * 0.8f, line = fmaxf(1.f, w / 16.f);
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    // Only inside the map's own area: the tab bar above it ends at layout y 468, the key hints below start at -468, and
    // the frame's stone rings cover x below -900 and above 877 (1.2.1 and 1.4.3 alike).
    dl->PushClipRect(ImVec2(x0 + (0.5f - 900.f / 1920.f) * pw, y0 + (0.5f - 468.f / 1080.f) * ph),
                     ImVec2(x0 + (0.5f + 877.f / 1920.f) * pw, y0 + (0.5f + 468.f / 1080.f) * ph), true);
    for (int i = 0; i < n; i++) {
        const float cx = x0 + (0.5f + dots[i].x / 1920.f) * pw, cy = y0 + (0.5f - dots[i].y / 1080.f) * ph;
        const float l = cx - w / 2, rt = cx + w / 2, top = cy - h / 2, bot = cy + h / 2, seam = cy - h * 0.12f;
        dl->AddCircleFilled(ImVec2(cx, cy), w * 0.78f, IM_COL32(0, 0, 0, 110), 20);
        dl->AddRectFilled(ImVec2(l, seam), ImVec2(rt, bot), IM_COL32(122, 74, 32, 255), w * 0.08f, ImDrawFlags_RoundCornersBottom);
        dl->AddRectFilled(ImVec2(l, top), ImVec2(rt, seam), IM_COL32(160, 100, 44, 255), w * 0.3f, ImDrawFlags_RoundCornersTop);
        dl->AddRectFilled(ImVec2(l, seam - line), ImVec2(rt, seam + line), IM_COL32(236, 196, 84, 255));
        dl->AddRectFilled(ImVec2(cx - w * 0.1f, seam - h * 0.12f), ImVec2(cx + w * 0.1f, seam + h * 0.18f), IM_COL32(246, 214, 110, 255), w * 0.04f);
        dl->AddRect(ImVec2(l, top), ImVec2(rt, bot), IM_COL32(30, 18, 6, 255), w * 0.2f, 0, line);
    }
    dl->PopClipRect();
}

static void coords_draw(float scale) {
    if (!coords_live()) return;
    static float xyz[3];
    static uint64_t last;
    uint64_t now = plat_now_ns();
    if (now - last > 200000000ull) {   // five times a second is enough to read
        last = now;
        if (!frame_step_player_pos(xyz)) return;
    }
    char text[64];
    snprintf(text, sizeof text, "%.1f  %.1f  %.1f", xyz[0], xyz[1], xyz[2]);
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    ImFont *font = ImGui::GetFont();
    float size = ImGui::GetFontSize(), pad = 4 * scale;
    ImVec2 p(12 * scale, 12 * scale);
    ImVec2 sz = font->CalcTextSizeA(size, FLT_MAX, 0, text);
    dl->AddRectFilled(p, ImVec2(p.x + sz.x + pad * 2, p.y + sz.y + pad * 2), IM_COL32(0, 0, 0, 150), 3 * scale);
    dl->AddText(font, size, ImVec2(p.x + pad, p.y + pad), IM_COL32(255, 255, 255, 235), text);
}

static const MenuTarget *g_target;
const MenuTarget *menu_target(void) { return g_target; }

extern "C" int menu_overlay_frame(uint64_t frame, const MenuTarget *t, const char **shot) {
    *shot = NULL;
    g_target = t;
    coords_feed_tick();   // runs with every present, whether or not anything is drawn
    update_tick();   // the toast when a background update download is ready
    cheats_frame(frame);   // the data cheats and the buttons of the cheats that need them held
    native_cheats_frame();   // the port's own switches: a setting changed outside the menu, followed
    menu_texpacks_frame();
    if (!g_test.parsed) test_parse();
    if (g_test.next_set < g_test.n_sets && frame >= g_test.sets[g_test.next_set].frame) test_apply_sets(frame);
    if (g_perf_save.exchange(0)) cfg_save();
    perf_tick(plat_now_ns(), t);
    amiibo_tick();
    autobuild_tick();   // the Autobuild test hooks (TOTK_TEST_AUTOBUILD)
    actor_page_tick();
    outfits_tick();   // an outfit card under way
    qol_apply();
    bool open = g_open.load(std::memory_order_relaxed);
    int coop_shown = coop_menu_overlay_begin();   // ui/coop_overlay.cpp: names, messages or a panel to draw
    if (!open) {
        // closed: the last change goes to totk.ini now, and the folders it needs start being made
        if (g_save_pending) g_save_pending = opt_save_tick(1) | folders_tick(true) | matl_save_tick(1);
        if (g_test.at && !g_test.opened && frame >= g_test.at) {
            g_test.opened = frame;
            g_test.page = 0;
            g_tab_request = 0;
            if (const char *row = cfg_get("TOTK_MENU_TEST_FOCUS")) opt_focus_key(row);
            set_open(1);
            open = true;
        } else if (!g_perf_mode && !coop_shown && !toast_live() && !coords_live() && !m1_durability_frames() && !armor_overlay_live() &&
                   !inv_armor_tab() && !inv_armor_pins() && !mods_overlay_live() && !guides_live() && !path_overlay_live() && !flight_overlay_live() && !map_chests_live() && !armor_effects_live() &&
                   !game_hud_live() && !screenshot_card()) {
            layout_edit_stop();
            return 0;
        }
    }
    if (g_failed_flag()) {
        set_open(0);
        return 0;
    }
    uint64_t t0 = plat_now_ns();
    if (!g_ctx_ok) make_context();
    float scale = menu_scale(t->height);
    // Check if amiibo page requested font rebuild (e.g., after refreshing directory with new files)
    bool amiibo_rebuild = amiibo_check_font_rebuild();
    // The atlas also follows the menu language: fonts_up merges that language's system font first, so its glyphs win
    // on the code points two fonts share; and the base font follows TOTK_MENU_FONT (g_font_file records the file the
    // atlas was built for, a refused one included, so a bad file does not rebuild every frame). A string compare per
    // menu frame; the game's frame path never gets here.
    const char *font_cfg = cfg_value("TOTK_MENU_FONT");
    if (!font_cfg) font_cfg = "";
    bool font_stale = g_font_scale != scale || strcmp(g_font_lang, menu_text_lang()) != 0 ||
                      strcmp(g_font_file, font_cfg) != 0;
    if (!vk_up(t) || ((font_stale || amiibo_rebuild) && !fonts_up(scale))) {
        rt_log("menu: Dear ImGui Vulkan back end set-up failed; the menu stays closed");
        g_failed.store(1);
        set_open(0);
        return 0;
    }
    int theme = menu_theme_current();
    // The custom theme draws from TOTK_MENU_COLORS, which the colour rows edit in place: rebuild the style whenever
    // the cfg changed under it (cfg_version bumps on every cfg_set), not only on a theme or scale change.
    unsigned cfg_ver = cfg_set_version();
    if (g_style_scale != scale || g_style_theme != theme ||
        (theme == MENU_THEME_CUSTOM && g_style_cfg_ver != cfg_ver)) {
        style_init(g_base_style, theme);
        ImGui::GetStyle() = g_base_style;
        ImGui::GetStyle().ScaleAllSizes(scale);
        g_style_scale = scale;
        g_style_theme = theme;
        g_style_cfg_ver = cfg_ver;
    }
    list_gpus(t->instance);
    ImGuiIO &io = ImGui::GetIO();
    int reset = g_reset.exchange(0);
    if (reset) {
        io.ClearInputKeys();
        io.ClearInputMouse();
        g_last_ns = 0;
        if (g_tab_request >= 0) g_focus_page = g_tab_request;   // opening on a given tab: its first row has the cursor
        else opt_focus_restore();   // reopening: the cursor and the scroll stay where the player left them
        if (GImGui->OpenPopupStack.Size) ImGui::ClosePopupToLevel(0, false);   // a confirmation left open on closing
        g_modal = false;
    }
    io.DisplaySize = ImVec2((float)t->width, (float)t->height);
    double dt = g_last_ns ? (t0 - g_last_ns) / 1e9 : 1 / 60.0;
    io.DeltaTime = (float)(dt < 1e-4 ? 1e-4 : dt > 0.1 ? 0.1 : dt);
    g_last_ns = t0;
    static bool typed;   // a chat message is typed over the game: the keyboard is its own
    bool typing = !open && coop_chat_typing();
    if (typing != typed) typed = typing, io.ClearInputKeys();
    if (typing) {
        drain_events(io);
    } else if (!open) {   // the overlay alone: no input reaches ImGui
    } else if (g_test.page < 0) {
        drain_events(io);
        pad_events(io, reset);
    } else {   // the test hook's pages: the user's input in a background test window must not change settings
        plat_mutex_lock(&ev_lock);
        ev_n = 0;
        plat_mutex_unlock(&ev_lock);
        test_keys_frame(io);
        if (g_test_page >= 0) g_tab_request = g_test_page, g_test_page = -1;
    }
    ImGui_ImplVulkan_NewFrame();
    ImGui::NewFrame();
    int folders_wait = open ? folders_tick(false) : 0;   // before the rows, whose notes it sets
    if (!open) layout_edit_stop();
    if (open && layout_edit_on()) {   // the layout editor in the menu's place: the game's own menu stays in full view
        if (!layout_edit_frame(scale)) set_open(0);
    } else if (open) {
        menu_bg_frame(t);   // the background draw list: under every window
        layout_dock(t->width, t->height, scale);
    }
    path_overlay_draw(t, scale);
    flight_overlay_draw(t, scale);
    game_hud_draw(t, scale);   // behind the menu: enemy health, stamina and the like
    guides_draw(t, scale);   // under the other overlays
    coop_menu_overlay_draw(t->width, t->height, scale, shot);
    perf_draw(t, scale);
    mods_overlay_draw(t, scale);
    toast_draw(t, scale);
    m1_durability_draw(t, scale);
    if (!open) armor_effects_draw(t);
    if (!open && inv_armor_tab()) armor_tab_draw(t);
    else armor_overlay_draw(t, scale);
    if (!open && inv_armor_pins()) armor_pins_draw(t);
    if (!open) map_chests_draw(t);
    coords_draw(scale);
    if (screenshot_card() && screenshot_taking()) outfit_card_draw(photo_draw_list(g_card_list), (int)t->width, (int)t->height);
    ImGui::Render();
    if (g_inv_list.frame == ImGui::GetFrameCount()) ImGui::GetDrawData()->AddDrawList(g_inv_list.list);
    if (open && !layout_edit_on()) dock_hide(ImGui::GetDrawData());
    if (open) g_save_pending = opt_save_tick(0) | folders_wait | matl_save_tick(0);
    g_cost_ns += plat_now_ns() - t0;
    if (g_prof_shot_req) {
        g_prof_shot_req = 0;
        *shot = g_prof_shot_path;
    }
    if (g_test.page >= 0 && frame >= g_test.opened + g_test.per_page * (uint64_t)(g_test.page + 1)) {
        static char path[512];   // this frame's image goes to a file; then the next tab, or the menu closes
        const char *dir = cfg_get("TOTK_MENU_TEST_DIR");
        snprintf(path, sizeof path, "%s/menu-test-%llu-%d.png", dir ? dir : ".", (unsigned long long)frame, g_test.page);
        *shot = path;
        // TOTK_MENU_TEST_QUERY=<words>[|<words>...]: after the pages, one more shot per query, of its search results
        const char *queries = cfg_get("TOTK_MENU_TEST_QUERY");
        int nq = 0;
        for (const char *q = queries; q && *q; nq++) q = strchr(q, '|') ? strchr(q, '|') + 1 : q + strlen(q);
        if (++g_test.page == menu_pages() + nq) {
            g_test.page = -1;
            g_query[0] = 0;
            set_open(0);   // the next frame lays out nothing
        } else if (g_test.page < menu_pages()) {
            g_tab_request = g_test.page;
            if (const char *row = cfg_get("TOTK_MENU_TEST_FOCUS")) opt_focus_key(row);
        } else {
            const char *q = queries;
            for (int i = menu_pages(); i < g_test.page; i++) q = strchr(q, '|') + 1;
            snprintf(g_query, sizeof g_query, "%.*s", (int)strcspn(q, "|"), q);
        }
    }
    return ImGui::GetDrawData()->TotalVtxCount > 0;
}

extern "C" int menu_overlay_photo(void) {
    const PhotoList &l = screenshot_card() ? g_card_list : g_inv_list;
    return g_ctx_ok && g_vk_ok && l.list && l.frame == ImGui::GetFrameCount() && l.list->VtxBuffer.Size > 0;
}

// A second set of vertex buffers in this frame: the back end has four (vk_up), enough for two frames in flight.
extern "C" void menu_overlay_photo_draw(VkCommandBuffer cb) {
    if (!menu_overlay_photo()) return;
    const ImDrawData *all = ImGui::GetDrawData();
    ImDrawData d;
    d.Valid = true;
    d.DisplayPos = all->DisplayPos;
    d.DisplaySize = all->DisplaySize;
    d.FramebufferScale = all->FramebufferScale;
    d.OwnerViewport = all->OwnerViewport;
    d.AddDrawList(screenshot_card() ? g_card_list.list : g_inv_list.list);
    ImGui_ImplVulkan_RenderDrawData(&d, cb);
}

extern "C" void menu_overlay_draw(VkCommandBuffer cb) {
    uint64_t t0 = plat_now_ns();
    ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), cb);
    g_cost_ns += plat_now_ns() - t0;
    if (++g_cost_frames == 600) {
        rt_log("menu: %.3f ms CPU per open frame (layout and recording, mean of 600)", g_cost_ns / 600 / 1e6);
        g_cost_ns = g_cost_frames = 0;
    }
}
