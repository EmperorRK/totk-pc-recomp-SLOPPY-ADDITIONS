
// The in-game menu: its look, its pages and what is drawn over the game. The parts it stands on have files of their own:
// input (menu_input), glyphs (menu_fonts), Dear ImGui's Vulkan side (menu_backend). It knows no window system (menu.h).
// Dear ImGui is used on the present path only, under gfx_present.c's present lock.
//
// The look (the colour themes, the rounding and spacing, the tabs and pages of menu_dock.inc) is ours; the pages are
// rows of option_rows.cpp.
#include <atomic>
#include <algorithm>
#include <string>
#include <unordered_map>
#include <vector>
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
#include "imgui_internal.h"   // the popup stack, a window's place among the others, its measured width
#include "backends/imgui_impl_vulkan.h"
#include "menu_palette.h"   // the menu's custom colour palette (a C header, its own guards)
#include "ui/amiibo_page.h"
#include "ui/choices.h"
#include "ui/menu_backend.h"
#include "ui/menu_folders.h"
#include "ui/menu_fonts.h"
#include "ui/menu_input.h"
#include "ui/menu_script.h"
#include "ui/menu_toast.h"
#include "ui/mod_text.h"
#include "ui/rate_meter.h"
#include "ui/autobuild_page.h"
#include "ui/outfits_page.h"
#include "ui/achievements_ui.h"
#include "ui/actor_page.h"
#include "ui/armor_effects_ui.h"
#include "ui/game_hud.h"
#include "ui/layout_edit.h"
#include "ui_layout.h"
#include "ui/binds_page.h"
#include "dev_console.h"
#include "ui/dev_console_ui.h"
#include "ui/armor_screen.h"
#include "ui/item_screen.h"
#include "ui/color_picker.h"
#include "ui/menu_bg.h"
#include "ui/pouch_draw.h"
#include "ui/menu_search.h"
#include "ui/new_settings.h"
#include "ui/option_rows.h"

extern "C" {
#include "achievements.h"
#include "amiibo.h"
#include "armor_dye.h"
#include "armor_look.h"
#include "armor_preview.h"
#include "armor_sets.h"
#include "bench.h"
#include "bench_flight.h"
#include "cheats.h"
#include "update.h"
#include "companion.h"
#include "cfg.h"
#include "gfx_presets.h"
#include "fx_bypass.h"
#include "first_person.h"
#include "ragdoll.h"
#include "teleport.h"
#include "true_pause.h"
#include "anim_player.h"
#include "glue_hide.h"
#include "zgw_play.h"
#include "zgw_masks.h"
#include "inv_cam.h"
#include "inv_look.h"
#include "fs.h"
#include "input.h"
#include "launcher_report.h"
#include "save_history.h"
#include "ov.h"
#include "ptbr_import.h"
#include "ui_text_user.h"
#include "input_map.h"
#include "coop_core.h"
#include "coop_chat.h"
#include "look_presets.h"
#include "shader_groups.h"
#include "vk_wlight.h"
#include "inv_bg.h"
#include "map_chests.h"
#include "map_hints.h"
#include "menu_cam.h"
#include "mods.h"
#include "motion_server.h"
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
int gfx_frame_gen_live(void);        // vk_presenter.c
int gfx_picture_rect(float out[4]);  // gfx_present.c: the picture in the window, fractions x, y, w, h; 0 before one
extern const int rt_game_version;
extern const char rt_port_label[];
void cheats_frame(uint64_t frame);   // cheats.c
bool tab_cheats(float scale);        // ui/cheats_tab.cpp; true: restart into the rebuild
// snd.h pulls in cpu.h through host.h: the one call the Sound tab needs from it, as declared there.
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
static void set_open(int open) { menu_set_open(open != 0); }
static float g_style_scale;       // the scale the style in use was sized for
static int g_style_theme = -1;    // the palette index g_base_style holds
static unsigned g_style_cfg_ver;  // the cfg_version the style was (re)built at; a colour edit bumps it
static ImGuiStyle g_base_style;   // the same style before sizing: as it is on a window of 1080 lines

// How large everything is drawn, 1 on a window of 1080 lines. It follows the window down to 720 lines and no further, so
// that a small window stays readable. Those 720 are lines at a display scale of 100 %: windows are measured in real
// pixels, and at 200 % the same small window has 1440 of them.
static float menu_scale(uint32_t window_lines) {
    const float smallest = 720.0f * (float)gfx_window_dpi() / 96.0f;
    return fmaxf((float)window_lines, smallest) / 1080.0f;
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

// Dear ImGui itself, without a look yet: the first frame gives it one (menu_overlay_frame).
static void start_imgui(void) {
    dock_fit();
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.ConfigFlags = ImGuiConfigFlags_NavEnableGamepad | ImGuiConfigFlags_NavEnableKeyboard;
    io.BackendPlatformName = "totk_menu";
    io.IniFilename = io.LogFilename = nullptr;   // it writes no files of its own beside the game
}

static void reset_all(void);
// ---- the test script (menu_script.h): TOTK_MENU_TEST and TOTK_MENU_TEST_SET, and beside them
// TOTK_MENU_TEST_QUERY=<words>[|<words>...]: after the last page, one more shot per query, of the search results.
// TOTK_MENU_TEST_FOCUS=<row id> (such as ##update_notes or TOTK_AUTO_UPDATE): on each tab that has that row, the cursor
// goes to it, so the page scrolls to it and the description pane shows its text.
// Among the keys of TOTK_MENU_TEST_SET some are no settings: totk.ini is written only by
// the pseudo-key SAVE=1 (cfg_save, as a row change does; a failed write shows the menu's save note). PICK_<key>=<value>
// sets a choice row's key as a pick from its list does, so the row's change handler runs on its next draw (a level row
// that writes other settings); the menu has to be open on the row's page then.
// The row functions (draw_page): each draws a set of related rows. Where a row stands in the menu is the plan's to say
// (ui/menu_dock.inc kDock), not the function's.
enum { TAB_DISPLAY, TAB_PERFORMANCE, TAB_IMAGE, TAB_LIGHTING, TAB_MATERIALS, TAB_COLOR, TAB_LOOKS, TAB_SHADERS,
       TAB_GAMEPLAY, TAB_ONLINE, TAB_PLAYERS, TAB_TRADE, TAB_CONNECTION, TAB_QOL, TAB_INVENTORY, TAB_CONTROLS, TAB_KEYBINDS, TAB_CAMERA,
       TAB_MODS, TAB_ZGW, TAB_TEXPACKS, TAB_AUTOBUILD, TAB_AMIIBO, TAB_ACTORS, TAB_OUTFITS, TAB_ACHIEVEMENTS, TAB_CHEATS,
       TAB_GENERAL, TAB_COMPANION, TAB_SOUND, TAB_ADVANCED, TAB_COUNT };
static MenuScript g_test;

static void test_read_once(void) {
    static bool read;
    if (read) return;
    read = true;
    g_test.read(cfg_get("TOTK_MENU_TEST"), cfg_get("TOTK_MENU_TEST_SET"));
    if (g_test.at || g_test.changes())
        rt_log("menu: test hook: open at frame %llu, %llu frames per page, %zu settings changes", (unsigned long long)g_test.at,
               (unsigned long long)g_test.per_page, g_test.changes());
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
    while (g_test.due(frame)) {
        const TestSet &t = g_test.take();
        rt_log("menu: test hook: frame %llu: %s=%s", (unsigned long long)frame, t.key, t.value);
        if (!strcmp(t.key, "TOTK_SAVE")) rt_log("menu: test hook: cfg_save %s", cfg_save() ? "wrote" : "failed");
        else if (!strncmp(t.key, "TOTK_PICK_", 10)) {
            char key[64];
            snprintf(key, sizeof key, "TOTK_%s", t.key + 10);
            opt_test_pick(key, t.value);
        }
        else if (!strcmp(t.key, "TOTK_FX_BYPASS_TEST")) fx_bypass_toggle();   // the effects bypass key without a keyboard
        else if (!strcmp(t.key, "TOTK_RESET_TEST")) reset_all();   // "Reset all settings" after its question
        else if (!strcmp(t.key, "TOTK_PRESET_TEST")) {   // the look presets' buttons: save:<name>, load:<name>, delete:<name>
            const std::string what = t.value;
            const size_t colon = std::min(what.find(':'), what.size());
            const char *name = what.c_str() + std::min(colon + 1, what.size());
            const int ok = !what.compare(0, colon, "save") ? look_preset_save(name) :
                           !what.compare(0, colon, "load") ? look_preset_load(name) :
                           !what.compare(0, colon, "delete") ? look_preset_delete(name) : 0;
            rt_log("menu: test hook: look preset %s %s", what.c_str(), ok ? "done" : "failed");
        }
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
            else if (!strcmp(what, "next")) armor_sets_hotkey(ARMOR_KEY_NEXT);
            else if (!strcmp(what, "prev")) armor_sets_hotkey(ARMOR_KEY_PREV);
            else if (!strcmp(what, "back")) armor_sets_hotkey(ARMOR_KEY_BACK);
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
        else cfg_set(t.key, t.value);   // any other key is a setting
    }
}

// A size typed as <width>x<height> (opt_typed_row) for key: set when both fit lo..hi, rounded down to even numbers
// (the game resolution keeps them even, resolution.c read_output); otherwise a toast says nothing changed.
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

#include "ui/screen_tab.inc"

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
// "display"), and under it the exact rate typed in, 30 to 360. A typed rate that is not in the list shows in the
// selector as "Custom (75 FPS)". Unset, the older fps60 = 0 still means 30.
static void row_fps_limit() {
    // 72 divides 144 Hz evenly and 80 divides 240 Hz
    static const char *const rates[] = {"30", "40", "45", "60", "72", "80", "90", "120", "144", "240", "360"};
    static const UiTextId rate_names[] = {UI_MENU_FPS_30, UI_MENU_FPS_40, UI_MENU_FPS_45, UI_MENU_FPS_60, UI_MENU_FPS_72,
                                          UI_MENU_FPS_80, UI_MENU_FPS_90, UI_MENU_FPS_120, UI_MENU_FPS_144,
                                          UI_MENU_FPS_240, UI_MENU_FPS_360};
    enum { RATES = sizeof rates / sizeof *rates };
    static char top[64], custom[48], custom_val[8];
    double hz = gfx_window_refresh_hz();
    if (hz > 0) snprintf(top, sizeof top, menu_text(UI_MENU_FPS_DISPLAY_HZ), hz);
    else snprintf(top, sizeof top, "%s", menu_text(UI_MENU_FPS_DISPLAY));
    // the limit in effect as frame_rate.c reads it: 0 for display, -2 for uncapped, above 360 is 360, anything else not 30..360 is 60
    const char *set = cfg_get("TOTK_FPS_LIMIT"), *old = cfg_get("TOTK_FPS60");
    int now;
    if (set && !strcasecmp(set, "display")) now = 0;
    else if (set && !strcasecmp(set, "uncapped")) now = -2;
    else if ((!set || !*set) && old && !strcmp(old, "0")) now = 30;
    else {
        now = (int)lround(cfg_double("TOTK_FPS_LIMIT"));
        if (now > 360) now = 360;
        if (now < 30) now = 60;
    }
    const char *vals[RATES + 3], *names[RATES + 3];
    int n = 0, cur = -1;
    for (int i = 0; i < RATES; i++, n++) {
        vals[n] = rates[i], names[n] = menu_text(rate_names[i]);
        if (now == atoi(rates[i])) cur = n;
    }
    vals[n] = "display", names[n] = top;
    if (now == 0) cur = n;
    n++;
    vals[n] = "uncapped", names[n] = menu_text(UI_MENU_FPS_UNCAPPED);
    if (now == -2) cur = n;
    n++;
    if (cur < 0) {   // a typed rate: its own entry, so the selector names what is in effect
        snprintf(custom_val, sizeof custom_val, "%d", now);
        snprintf(custom, sizeof custom, menu_text(UI_MENU_FPS_CUSTOM), now);
        vals[n] = custom_val, names[n] = custom, cur = n++;
    }
    opt_choice_list("TOTK_FPS_LIMIT", UI_MENU_FPS_LIMIT, vals, names, n, UI_MENU_FPS_LIMIT_DESC, cur);
    // the monitor's rate shows as its number, so typing or stepping starts from it
    int exact = now > 0 ? now : now == 0 && hz > 0 ? (int)fmin(lround(hz), 360) : -1;
    opt_number_entry("##fps_limit_exact", "TOTK_FPS_LIMIT", UI_MENU_FPS_EXACT, UI_MENU_FPS_EXACT_DESC, 30, 360, exact,
                     "%d FPS");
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

// Recommended for this PC (cfg_device.c cfg_recommended_preset): the row names the profile, its description lists the
// values it would change before anything is applied, and applying it says whether totk.ini took them.
static void row_device_preset(void) {
    int mw = 0, mh = 0;
    gfx_window_monitor_size(&mw, &mh);
    const std::vector<std::string> &cards = graphics_cards();
    const char *gpu = cards.empty() ? "" : cards[0].c_str();
    const char *gi = cfg_get("TOTK_GPU_INDEX");
    if (gi && *gi) {
        int idx = atoi(gi);
        if (idx >= 0 && idx < (int)cards.size()) gpu = cards[idx].c_str();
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

// Graphics preset (gfx_presets.c). It replaces many settings, so left, right and the list only choose: what the choice
// would change stands in the description and in the question, and nothing is written before the player says yes there
// (gfx_preset_confirm). A pick from the list asks at once, a choice made with left and right through the row below it.
static char g_preset_choice[16];   // "": the one in use
static std::string preset_changes(const char *name) {
    char text[2048];
    gfx_preset_preview(name, text, sizeof text);
    return text;
}

static void row_gfx_preset(void) {
    static const struct { const char *value; UiTextId name; } all[] = {
        {"potato", UI_MENU_GFX_PRESET_POTATO}, {"low", UI_MENU_GFX_PRESET_LOW}, {"original", UI_MENU_GFX_PRESET_ORIGINAL},
        {"high", UI_MENU_GFX_PRESET_HIGH}, {"savage", UI_MENU_GFX_PRESET_SAVAGE}, {"handheld", UI_MENU_GFX_PRESET_HANDHELD},
        {"own", UI_MENU_GFX_PRESET_OWN}, {"custom", UI_MENU_GFX_PRESET_CUSTOM}};
    const char *in_use = gfx_preset_current(), *values[IM_ARRAYSIZE(all)], *names[IM_ARRAYSIZE(all)];
    int n = 0, current = 0, chosen = -1;
    for (const auto &p : all) {
        if (!strcmp(p.value, "own") && !gfx_preset_has_own()) continue;
        if (!strcmp(p.value, "custom") && strcmp(in_use, "custom")) continue;   // no choice, only what the settings are
        if (!strcmp(p.value, in_use)) current = n;
        if (!strcmp(p.value, g_preset_choice)) chosen = n;
        values[n] = p.value, names[n++] = menu_text(p.name);
    }
    if (chosen < 0) chosen = current;
    std::string desc = menu_text(UI_MENU_GFX_PRESET_DESC);
    if (chosen != current) desc += std::string("\n\n") + menu_text(UI_MENU_DEVICE_PRESET_PREVIEW) + "\n" + preset_changes(values[chosen]);
    const bool listed = opt_pick_text("TOTK_GFX_PRESET", menu_text(UI_MENU_GFX_PRESET), names, n, &chosen, desc.c_str(),
                                      chosen != current ? menu_text(UI_MENU_GFX_PRESET_PENDING) : nullptr);
    snprintf(g_preset_choice, sizeof g_preset_choice, "%s", chosen != current ? values[chosen] : "");
    if (chosen == current) return;
    desc = std::string(menu_text(UI_MENU_GFX_PRESET_APPLY_DESC)) + "\n\n" + preset_changes(values[chosen]);
    const bool pressed = opt_text_row("##gfx_preset_apply", menu_text(UI_MENU_GFX_PRESET_APPLY), names[chosen], nullptr, desc.c_str(),
                                      false) == 2;
    if (listed || pressed) ask_popup("##gfx_preset_confirm");
}

// Display: the window, the output picture and how the game image is fitted to it. What renders the 3D scene is on
// Image quality, the frame rate on Performance; both are linked here because players look for them here first.
static void tab_display(float scale) {
    opt_begin("##screen", scale);
    row_device_preset();
    row_gfx_preset();
    opt_toggle("TOTK_LOW_RAM", UI_MENU_LOW_RAM, UI_MENU_LOW_RAM_DESC);

    opt_group(UI_MENU_GRP_WINDOW);
    static const UiTextId window_mode[] = {UI_MENU_WM_WINDOWED, UI_MENU_WM_BORDERLESS, UI_MENU_WM_EXCLUSIVE};
    opt_choice("TOTK_FULLSCREEN", UI_MENU_WINDOW_MODE, window_mode, 3, UI_MENU_WINDOW_MODE_DESC, window_mode_note());
    row_borderless_monitors();
    row_window_size();
    // in cfg_table.c's value order (mailbox|fifo|immediate|adaptive): opt_choice pairs names and values by position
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
        opt_toggle("TOTK_BENCH_HIDE", UI_MENU_BENCH_HIDE, UI_MENU_BENCH_HIDE_DESC);
        opt_toggle("TOTK_BENCH_MUTE", UI_MENU_BENCH_MUTE, UI_MENU_BENCH_MUTE_DESC);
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
    if (!strcmp(engine, "fsr3") || !strcmp(engine, "fsr4"))   // FSR's own sharpening (upscaler.c upscaler_run)
        opt_slider("TOTK_FSR_SHARPNESS", UI_MENU_FSR_SHARPNESS, 0, 100, UI_MENU_FSR_SHARPNESS_DESC, 5, "%.0f %%");
    if (!strcmp(engine, "dlss")) {   // DLSS's model, its characters' mask and its other switches (FSR has none)
        static const UiTextId preset[] = {UI_MENU_DLSS_PRESET_DEFAULT, UI_MENU_DLSS_PRESET_K, UI_MENU_DLSS_PRESET_J,
                                          UI_MENU_DLSS_PRESET_M, UI_MENU_DLSS_PRESET_L};   // cfg_table.c's order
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
    opt_toggle("TOTK_DISTANCE_FADE", UI_MENU_DISTANCE_FADE, UI_MENU_DISTANCE_FADE_DESC);
    row_grass_range();
    opt_toggle("TOTK_LOD_STEADY", UI_MENU_LOD_STEADY, UI_MENU_LOD_STEADY_DESC);
}

// The effects laid over the scene and the finished picture (vk_exposure.c, vk_post.c).
static void rows_picture(void) {
    opt_slider("TOTK_WATERCOLOR", UI_MENU_WATERCOLOR, 0, 16, UI_MENU_WATERCOLOR_DESC, 1, "%.0f px");
    if (cfg_double("TOTK_WATERCOLOR") > 0)
        opt_slider("TOTK_WATERCOLOR_EDGES", UI_MENU_WATERCOLOR_EDGES, 0, 100, UI_MENU_WATERCOLOR_EDGES_DESC, 5, "%.0f %%");
    static const UiTextId deband_lv[] = {UI_MENU_GTAO_OFF, UI_MENU_GTAO_LOW, UI_MENU_GTAO_MED, UI_MENU_GTAO_HIGH};
    opt_choice("TOTK_DEBAND", UI_MENU_DEBAND, deband_lv, 4, UI_MENU_DEBAND_DESC);
    static const UiTextId retro_modes[] = {UI_MENU_OFF, UI_MENU_RETRO_CRT, UI_MENU_RETRO_LCD,
                                           UI_MENU_RETRO_PIXELATE, UI_MENU_RETRO_ANAGLYPH};
    opt_choice("TOTK_RETRO_FILTER", UI_MENU_RETRO_FILTER, retro_modes, 5, UI_MENU_RETRO_FILTER_DESC);
    if (strcmp(cfg_stored("TOTK_RETRO_FILTER"), "off"))
        opt_slider("TOTK_RETRO_STRENGTH", UI_MENU_RETRO_STRENGTH, 0, 100, UI_MENU_RETRO_STRENGTH_DESC, 5, "%.0f %%");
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
        opt_toggle("TOTK_GTAO_HALF_RES", UI_MENU_GTAO_HALF_RES, UI_MENU_GTAO_HALF_RES_DESC);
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

    opt_group(UI_MENU_GRP_LAMPS);
    opt_slider("TOTK_LAMP_STRENGTH", UI_MENU_LAMP_STRENGTH, 0, 300, UI_MENU_LAMP_STRENGTH_DESC, 5, "%.0f %%");
    opt_slider("TOTK_LAMP_TINT", UI_MENU_LAMP_TINT, 0, 100, UI_MENU_LAMP_TINT_DESC, 5, "%.0f %%");
    if (cfg_double("TOTK_LAMP_TINT") > 0)
        opt_slider("TOTK_LAMP_HUE", UI_MENU_LAMP_HUE, 0, 360, UI_MENU_SKY_HUE_DESC, 10, "%.0f");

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
                                           UI_MENU_EMITTER_EMBERS, UI_MENU_PART_SNOW, UI_MENU_EMITTER_SPARKLES,
                                           UI_MENU_EMITTER_FIREWORKS};
        opt_choice("TOTK_EMITTER_KIND", UI_MENU_EMITTER_KIND, em_kind, 7, UI_MENU_EMITTER_KIND_DESC);
        opt_slider("TOTK_EMITTER_AMOUNT", UI_MENU_EMITTER_AMOUNT, 10, 300, UI_MENU_EMITTER_AMOUNT_DESC, 10, "%.0f %%");
        opt_slider("TOTK_EMITTER_RADIUS", UI_MENU_EMITTER_RADIUS, 1, 20, UI_MENU_EMITTER_RADIUS_DESC, 1, "%.0f m");
        static char em_count[48];
        snprintf(em_count, sizeof em_count, menu_text(UI_MENU_EMITTER_COUNT), vk_emitters_count());
        if (opt_button("##emitter_place", UI_MENU_EMITTER_PLACE, UI_MENU_EMITTER_PLACE_DESC, em_count)) vk_emitters_hotkey();
        if (opt_button("##emitter_clear", UI_MENU_EMITTER_CLEAR, UI_MENU_EMITTER_CLEAR_DESC)) vk_emitters_clear();
    }

    // scenery.c: the game's own fog, light and cloud tables, changed when rom_made.c serves them at start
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
            opt_slider("TOTK_RT_AMBIENT", UI_MENU_RT_AMBIENT, 0, 100, UI_MENU_RT_AMBIENT_DESC, 5, "%.0f %%");
            opt_toggle("TOTK_HWRT_CHARS", UI_MENU_RT_CHARS, UI_MENU_RT_CHARS_DESC);
            opt_toggle("TOTK_HWRT_LIGHTS", UI_MENU_RT_LIGHTS, UI_MENU_RT_LIGHTS_DESC);
            opt_toggle("TOTK_HWRT_GAME_LIGHTS", UI_MENU_RT_GAME_LIGHTS, UI_MENU_RT_GAME_LIGHTS_DESC);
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

// What a material does to a surface, in a few words.
static const char *matl_look_text(int kind) {
    static const UiTextId T[] = {
        UI_MENU_MATL_LOOK_GLOSS, UI_MENU_MATL_LOOK_CLOTH, UI_MENU_MATL_LOOK_LEATHER, UI_MENU_MATL_LOOK_SILK,
        UI_MENU_MATL_LOOK_METAL, UI_MENU_MATL_LOOK_FUR, UI_MENU_MATL_LOOK_SKIN, UI_MENU_MATL_LOOK_THIN_SKIN,
        UI_MENU_MATL_LOOK_RUBBER, UI_MENU_MATL_LOOK_LATEX, UI_MENU_MATL_LOOK_PLASTIC, UI_MENU_MATL_LOOK_GEM,
        UI_MENU_MATL_LOOK_GLASS, UI_MENU_MATL_LOOK_SCALES, UI_MENU_MATL_LOOK_WET, UI_MENU_MATL_LOOK_STONE,
        UI_MENU_MATL_LOOK_BONE, UI_MENU_MATL_LOOK_EMISSIVE};
    static_assert(sizeof T / sizeof *T == VK_MATL_KIND_HAIR, "a text per colour of the material view");
    return menu_text(T[kind]);
}

// A colour's name in the material view: the material's, with a capital where the catalog has it in lower case.
static void matl_color_name(int kind, char *out, size_t cap) {
    snprintf(out, cap, "%s", kind ? matl_kind_text(kind) : menu_text(UI_MENU_MATL_KIND_GLOSS));
    if (out[0] >= 'a' && out[0] <= 'z') out[0] -= 'a' - 'A';
}

// The material view's colours, a row each: what the material does, A takes it to the sliders below. The kind picked, 0 none.
static int matl_color_rows(void) {
    int picked = 0;
    opt_group_text(menu_text(UI_MENU_MATL_GRP_COLORS));
    opt_text_str(menu_text(UI_MENU_MATL_COLORS_NOTE));
    for (int k = 1; k <= VK_MATL_KIND_HAIR; k++) {
        const int kind = k % VK_MATL_KIND_HAIR;   // the gloss without a material comes last
        char id[32], name[96];
        snprintf(id, sizeof id, "##matl_color_%d", kind);
        matl_color_name(kind, name, sizeof name);
        if (opt_swatch_row(id, name, matl_look_text(kind),
                           menu_text(kind ? UI_MENU_MATL_COLOR_DESC : UI_MENU_MATL_COLOR_GLOSS_DESC),
                           vk_matlayer_debug_color(kind)) == 2 && kind)
            picked = kind;
    }
    return picked;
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
    static int cur_idx = 0;   // 0..17 -> kind 1..18 (Cloth..Hair)
    if (dbg || opt_capturing())
        if (int kind = matl_color_rows()) cur_idx = kind - 1, opt_focus_key("##matl_kind");

    matl_item_rows();
    matl_pick_rows();

    opt_group_text(menu_text(UI_MENU_MATL_GRP_MATERIAL));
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

    // 8.65 Colour-Vision (Colour-Blindness) Filter (SDR & HDR present pass)
    opt_group(UI_MENU_GRP_COLORBLIND);
    static const UiTextId cb_modes[] = {UI_MENU_CB_OFF, UI_MENU_CB_PROTANOPIA, UI_MENU_CB_DEUTERANOPIA, UI_MENU_CB_TRITANOPIA};
    opt_choice("TOTK_COLORBLIND_MODE", UI_MENU_COLORBLIND_MODE, cb_modes, 4, UI_MENU_COLORBLIND_MODE_DESC);
    if (strcmp(cfg_stored("TOTK_COLORBLIND_MODE"), "off"))
        opt_slider("TOTK_COLORBLIND_STRENGTH", UI_MENU_COLORBLIND_STRENGTH, 10, 100, UI_MENU_COLORBLIND_STRENGTH_DESC, 5, "%.0f %%");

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
    opt_toggle("TOTK_SCREENSHOT_CLIPS", UI_MENU_SHOT_CLIPS, UI_MENU_SHOT_CLIPS_DESC);
    static const UiTextId clip_res[] = {UI_MENU_CLIP_RES_480, UI_MENU_CLIP_RES_720, UI_MENU_CLIP_RES_1080};
    opt_choice("TOTK_SCREENSHOT_CLIP_RES", UI_MENU_CLIP_RES, clip_res, 3, UI_MENU_CLIP_RES_DESC);
    static const UiTextId clip_fps[] = {UI_MENU_CLIP_FPS_15, UI_MENU_CLIP_FPS_30, UI_MENU_CLIP_FPS_60};
    opt_choice("TOTK_SCREENSHOT_CLIP_FPS", UI_MENU_CLIP_FPS, clip_fps, 3, UI_MENU_CLIP_FPS_DESC);
    opt_slider("TOTK_SCREENSHOT_CLIP_TIME", UI_MENU_CLIP_TIME, 5, 60, UI_MENU_CLIP_TIME_DESC, 5, "%.0f s");
    static const UiTextId clip_qual[] = {UI_MENU_CLIP_QUAL_LOW, UI_MENU_CLIP_QUAL_MED, UI_MENU_CLIP_QUAL_HIGH};
    opt_choice("TOTK_SCREENSHOT_CLIP_QUALITY", UI_MENU_CLIP_QUALITY, clip_qual, 3, UI_MENU_CLIP_QUALITY_DESC);
    opt_toggle("TOTK_SCREENSHOT_CLIP_AUDIO", UI_MENU_CLIP_AUDIO, UI_MENU_CLIP_AUDIO_DESC);
    opt_slider("TOTK_SCREENSHOT_CLIP_HOLD", UI_MENU_CLIP_HOLD, 0.2f, 2.0f, UI_MENU_CLIP_HOLD_DESC, 0.1f, "%.1f s");
    static ActionNote clips_note;
    if (opt_button("##clips_open", UI_MENU_CLIP_OPEN, UI_MENU_CLIP_OPEN_DESC, action_value(clips_note, UI_MENU_CLIP_OPEN)) &&
        !gameplay_clip_open_folder())
        action_done(clips_note, false);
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

// The time played, in all and since this start (playtime.c). Without a profile folder it is not counted and not shown.
static void row_play_time(void) {
    uint64_t all, now;
    if (!playtime_get(&all, &now)) return;
    const auto hours = [](uint64_t seconds) {
        char text[64];
        snprintf(text, sizeof text, menu_text(UI_MENU_PLAY_TIME_HM), (unsigned long long)(seconds / 3600),
                 (unsigned)(seconds % 3600 / 60));
        return std::string(text);
    };
    char since[96];
    snprintf(since, sizeof since, menu_text(UI_MENU_PLAY_TIME_SESSION), hours(now).c_str());
    opt_text_row("##play_time", menu_text(UI_MENU_PLAY_TIME), hours(all).c_str(), since, menu_text(UI_MENU_PLAY_TIME_DESC), false);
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
// font parser cannot read falls back to the built-in font with a log line (ui/menu_fonts.cpp menu_fonts_build).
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
    opt_toggle("TOTK_RTL_TEXT", UI_MENU_RTL_TEXT, UI_MENU_RTL_TEXT_DESC);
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

// The devices to play on, by the names SDL knows them by (TOTK_AUDIO_DEVICE). While the row is on the screen they are
// asked for once a second, so headphones plugged in show up. One that is gone stays named as the choice: the game plays
// on the system's default until it is back (snd_out.c follow_devices).
static void row_audio_device(void) {
    static char devices[16][AUDIO_DEVICE_NAME_MAX];
    static int found, last_drawn = -2;
    static double ask_again;
    const int picture = ImGui::GetFrameCount();
    const bool was_on_screen = picture - last_drawn <= 1;
    last_drawn = picture;
    if (!was_on_screen || ImGui::GetTime() >= ask_again) {
        found = audio_output_devices(devices, (int)std::size(devices));
        ask_again = ImGui::GetTime() + 1;
    }
    Choices list;
    list.add("", menu_text(UI_MENU_AUDIO_DEVICE_DEFAULT));
    for (int i = 0; i < found; i++) list.add(devices[i], devices[i]);
    const bool by_word = !strcmp(cfg_value("TOTK_AUDIO_DEVICE"), "default");   // the other way to write "none chosen"
    opt_choice_list("TOTK_AUDIO_DEVICE", UI_MENU_AUDIO_DEVICE, list.values(), list.names(), list.count(),
                    UI_MENU_AUDIO_DEVICE_DESC, by_word ? 0 : -1);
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

// "in use: Xbox": which layout Automatic chose for the pad that is connected. Null without one, or when the player chose.
static const char *pad_layout_note(void) {
    const int layout = input_pad_layout();
    if (strcmp(cfg_value("TOTK_PAD_LAYOUT"), "auto") || layout < 0) return nullptr;
    const UiTextId name = layout == PAD_LAYOUT_XBOX ? UI_MENU_PAD_LAYOUT_XBOX : UI_MENU_PAD_LAYOUT_NINTENDO;
    static char note[96];
    snprintf(note, sizeof note, menu_text(UI_MENU_PAD_LAYOUT_IN_USE), menu_text(name));
    return note;
}

// The first action that key presses in these bindings, -1 for none. All of an action's keys count, not just the two its
// row shows.
static int key_action(const InputMap *m, int key) {
    int action = 0;
    for (; action < ACTION_COUNT; action++) {
        uint8_t keys[INPUT_BINDING_MAX];
        const int n = input_map_keys_of(m, action, keys, INPUT_BINDING_MAX);
        if (n > 0 && memchr(keys, key, (size_t)n)) return action;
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
        {"TOTK_FPS_PANIC_KEY", UI_MENU_FPS_PANIC_KEY},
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
        {"TOTK_ARMOR_PREV_KEY", UI_MENU_ARMOR_PREV_KEY},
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
        "TOTK_WORLD_LIGHT_KEY", "TOTK_ARMOR_NEXT_KEY", "TOTK_ARMOR_PREV_KEY", "TOTK_ARMOR_BACK_KEY",
        "TOTK_FIRST_PERSON_KEY",
        "TOTK_RAGDOLL_KEY", "TOTK_HOOD_KEY", "TOTK_PAUSE_KEY", "TOTK_EFFECTS_BYPASS_KEY",
        "TOTK_EMITTER_KEY", "TOTK_ANIM_KEY", "TOTK_ZGW_POSE_KEY",
        "TOTK_COOP_CHAT_KEY", "TOTK_COOP_LOCAL_KEY", "TOTK_COOP_PRIVATE_KEY",
        "TOTK_COOP_TEAM_KEY",
        "TOTK_SPAWN_AGAIN_KEY", "TOTK_GLOSS_PICK_KEY", "TOTK_FPS_PANIC_KEY",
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
        {"TOTK_ARMOR_PREV_PAD", UI_MENU_ARMOR_PREV_PAD},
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

// The key that makes Link walk: a few likely ones to pick from; totk.ini takes any that input_map.c has a name for. "Off"
// is written as "none", because leaving the setting out means its default. Its note names an action the same key
// presses, as Shift does in the bindings the game comes with: Link then walks and does that.
static void row_walk_key(void) {
    Choices list;
    list.add("none", menu_text(UI_MENU_OFF));
    list.add("lshift", "Shift");
    list.add("lalt", "Alt");
    list.add("lctrl", "Ctrl");
    list.add("tab", "Tab");
    list.add("capslock", "Caps Lock");
    char note[64];
    opt_choice_list("TOTK_WALK_KEY", UI_MENU_WALK_KEY, list.values(), list.names(), list.count(), UI_MENU_WALK_KEY_DESC, -1,
                    key_taken("TOTK_WALK_KEY", note, sizeof note));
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

// The flying camera's other hotkeys (freecam_input.c), a combo and a key each.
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

static void row_fps_panic_key(void) {
    static char note[64];
    binds_key_row("TOTK_FPS_PANIC_KEY", UI_MENU_FPS_PANIC_KEY, UI_MENU_FPS_PANIC_KEY_DESC,
                  key_taken("TOTK_FPS_PANIC_KEY", note, sizeof note));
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
    static char note[3][64], lr[3][128], zlzr[3][128], pad_note[3][64];
    static const char *const next_combos[] = {"none", "l+r+dpad_right", "zl+zr+dpad_right"};
    static const char *const prev_combos[] = {"none", "l+r+dpad_left", "zl+zr+dpad_left"};
    static const char *const back_combos[] = {"none", "l+r+rstick", "zl+zr+rstick"};
    static const int lasts[] = {PAD_DPAD_RIGHT, PAD_RSTICK, PAD_DPAD_LEFT};
    const char *names[3][3];
    for (int k = 0; k < 3; k++) {
        const int last = lasts[k];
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
    opt_choice_list("TOTK_ARMOR_PREV_PAD", UI_MENU_ARMOR_PREV_PAD, prev_combos, names[2], 3, UI_MENU_ARMOR_PREV_PAD_DESC,
                    -1, pad_taken("TOTK_ARMOR_PREV_PAD", pad_note[2], sizeof pad_note[2]));
    binds_key_row("TOTK_ARMOR_PREV_KEY", UI_MENU_ARMOR_PREV_KEY, UI_MENU_ARMOR_PREV_KEY_DESC,
                  key_taken("TOTK_ARMOR_PREV_KEY", note[2], sizeof note[2]));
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

// The confirmation of "Restart now", over the menu; Cancel has the cursor first. The bottom row offers it on every
// tab, the prompts note and the cheats rebuild open it too. Restart writes totk.ini, then closes the game as Quit does
// and starts it again (gfx_window_request_restart). From the General tab's Install now (restart_update) it asks to
// install the staged update instead: the game closes and the setup starts it again (update_install_arm). It waits while the game writes a save, and the game stays when
// totk.ini cannot be written, as a changed setting would not come back. From the Cheats tab (restart_rebuild) Restart
// also lets the next start rebuild for cheats whose last rebuild failed (cheats_rebuild_allow).
static bool restart_rebuild;

// A question in the middle of the window, opened with ask_popup. No has the cursor, and Esc or B is a No. trouble, when
// there is one, stands under the question in red; ready false greys out Yes. list: lines under the question, in as many
// columns as the window's height asks for, so that nothing has to scroll; details: a text under those.
enum Answer { NOT_YET, NO, YES };
static void ask_list(const std::string &list) {
    std::vector<std::string> columns;
    const int other_lines = 9;   // the question, the details, the buttons and the edges
    const int rows = std::max((int)(ImGui::GetMainViewport()->Size.y / ImGui::GetTextLineHeight()) - other_lines, 4);
    int n = 0;
    for (size_t at = 0, end; at < list.size(); at = end + 1, n++) {
        end = std::min(list.find('\n', at), list.size());
        if (n % rows == 0) columns.emplace_back();
        else columns.back() += '\n';
        columns.back().append(list, at, end - at);
    }
    for (size_t i = 0; i < columns.size(); i++) {
        if (i) ImGui::SameLine(0, 2 * ImGui::GetFontSize());
        ImGui::TextUnformatted(columns[i].c_str());   // one text each: closer lines than one item a line
    }
}
static Answer ask(const char *id, UiTextId question, const char *trouble, UiTextId yes, UiTextId no, bool ready,
                  const char *details = nullptr, const std::string &list = {}) {
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(id, nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDecoration)) return NOT_YET;
    ImGui::TextUnformatted(menu_text(question));
    if (!list.empty()) ImGui::Spacing(), ask_list(list), ImGui::Spacing();
    if (details) ImGui::TextUnformatted(details);
    if (trouble) ImGui::TextColored(ImVec4(0.95f, 0.45f, 0.35f, 1), "%s", trouble);
    ImGui::Spacing();
    const float widest = std::max(ImGui::CalcTextSize(menu_text(yes)).x, ImGui::CalcTextSize(menu_text(no)).x);
    const ImVec2 size(widest + 4 * ImGui::GetStyle().FramePadding.x, 0);
    Answer answer = NOT_YET;
    if (ImGui::Button(menu_text(no), size)) answer = NO;
    if (ImGui::IsWindowAppearing()) ImGui::SetItemDefaultFocus();
    ImGui::SameLine();
    ImGui::BeginDisabled(!ready);
    if (ImGui::Button(menu_text(yes), size)) answer = YES;
    ImGui::EndDisabled();
    for (const ImGuiKey back : {ImGuiKey_Escape, ImGuiKey_GamepadFaceRight})
        if (ImGui::IsKeyPressed(back, false)) answer = NO;
    if (answer == NO) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    return answer;
}

static void restart_confirm(void) {
    const bool saving = fs_save_busy() != 0;
    const char *trouble = saving               ? menu_text(UI_MENU_RESTART_SAVING)
                          : !cfg_last_save_ok() ? menu_text(UI_MENU_SAVE_FAILED)
                                                : nullptr;
    const Answer answer = ask("##restart_confirm", restart_update ? UI_MENU_UPDATE_CONFIRM : UI_MENU_RESTART_CONFIRM, trouble,
                              restart_update ? UI_MENU_UPDATE_YES : UI_MENU_RESTART_YES, UI_MENU_RESET_NO, !saving);
    if (answer == NO) {
        opt_focus_key(restart_update ? "##update_install" : g_asked_from);   // back on the row it came from
        restart_rebuild = restart_update = false;
    } else if (answer == YES && cfg_save()) {   // the question stays open until the game closes
        if (restart_update) {
            if (update_install_arm()) gfx_window_request_close();   // gfx_window_closed starts the install
            return;
        }
        if (restart_rebuild) cheats_rebuild_allow();
        gfx_window_request_restart();
    }
}

// The question before a graphics preset (row_gfx_preset): every setting it changes, and that there is a way back.
static void gfx_preset_confirm(void) {
    const bool own = !strcmp(g_preset_choice, "own");
    std::string list;
    if (*g_preset_choice && ImGui::IsPopupOpen("##gfx_preset_confirm")) list = preset_changes(g_preset_choice);
    const Answer answer = ask("##gfx_preset_confirm", own ? UI_MENU_DEVICE_PRESET_PREVIEW : UI_MENU_GFX_PRESET_CONFIRM, nullptr,
                              UI_MENU_GFX_PRESET_YES, UI_MENU_RESET_NO, *g_preset_choice != 0,
                              own ? nullptr : menu_text(UI_MENU_GFX_PRESET_KEPT), list);
    if (answer == NOT_YET) return;
    if (answer == YES) {
        menu_toast(gfx_preset_apply(g_preset_choice) ? UI_MENU_GFX_PRESET_APPLIED : UI_MENU_SAVE_FAILED, 3500);
        ImGui::ClosePopupToLevel(0, true);
    }
    g_preset_choice[0] = 0;
    opt_focus_key("TOTK_GFX_PRESET");   // the row below it is gone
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
    opt_toggle("TOTK_TAP_SPRINT", UI_MENU_TAP_SPRINT, UI_MENU_TAP_SPRINT_DESC);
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
    if (input_gyro_calibration_enabled()) {   // switched off, the game does not use what a calibration finds
        char pad[128] = "", said[192] = "";
        switch (input_motion_calib_state(pad, sizeof pad)) {
        case MOTION_CALIB_COLLECTING: snprintf(said, sizeof said, "%s", menu_text(UI_MENU_GYRO_CALIBRATE_WAIT)); break;
        case MOTION_CALIB_MOVED: snprintf(said, sizeof said, "%s", menu_text(UI_MENU_GYRO_CALIBRATE_MOVED)); break;
        case MOTION_CALIB_FAILED: snprintf(said, sizeof said, "%s", menu_text(UI_MENU_GYRO_CALIBRATE_FAILED)); break;
        case MOTION_CALIB_DONE: snprintf(said, sizeof said, menu_text(UI_MENU_GYRO_CALIBRATED), pad); break;
        }
        if (opt_button("##gyro_calib", UI_MENU_GYRO_CALIBRATE, UI_MENU_GYRO_CALIBRATE_DESC, said)) input_motion_calibrate();
    }
    opt_toggle("TOTK_GYRO_AUTO_BIAS", UI_MENU_GYRO_AUTO_BIAS, UI_MENU_GYRO_AUTO_BIAS_DESC);
    opt_toggle("TOTK_GYRO_ROLL_FREE", UI_MENU_GYRO_ROLL_FREE, UI_MENU_GYRO_ROLL_FREE_DESC);
    {   // motion_server.c
        const char *server = cfg_value("TOTK_MOTION_SERVER");
        const int state = *server ? motion_server_state() : MOTION_SERVER_OFF;
        char typed[144];
        // the description says what is wrong: the pages that list their rows by key show no free text
        if (opt_typed_row("TOTK_MOTION_SERVER", UI_MENU_MOTION_SERVER,
                          state == MOTION_SERVER_WAITING ? UI_MENU_MOTION_SERVER_WAITING
                          : state == MOTION_SERVER_BAD   ? UI_MENU_MOTION_SERVER_BAD
                                                         : UI_MENU_MOTION_SERVER_DESC,
                          *server ? server : menu_text(UI_MENU_OFF), ".:/", typed, sizeof typed)) {
            cfg_set("TOTK_MOTION_SERVER", typed);
            opt_save_soon();
        }
    }
    opt_slider("TOTK_RUMBLE_STRENGTH", UI_MENU_RUMBLE_STRENGTH, 0, 300, UI_MENU_RUMBLE_STRENGTH_DESC, 10, "%.0f %%");
    opt_slider("TOTK_RUMBLE_CURVE", UI_MENU_RUMBLE_CURVE, 0.2f, 1.5f, UI_MENU_RUMBLE_CURVE_DESC, 0.05f, "%.2f");
    opt_toggle("TOTK_RUMBLE_TRIGGERS", UI_MENU_RUMBLE_TRIGGERS, UI_MENU_RUMBLE_TRIGGERS_DESC);
    opt_toggle("TOTK_RUMBLE_HD", UI_MENU_RUMBLE_HD, UI_MENU_RUMBLE_HD_DESC);
    opt_group(UI_MENU_GRP_MOUSE);
    static const UiTextId mouse_modes[] = {UI_MENU_MOUSE_STICK, UI_MENU_MOUSE_DIRECT};
    opt_choice("TOTK_MOUSE_MODE", UI_MENU_MOUSE_MODE, mouse_modes, 2, UI_MENU_MOUSE_MODE_DESC);
    {   // the mouse camera and the cursor capture (input.c mouse_camera); 0 on the slider reads "Off"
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
    {
        static const char *const combos[] = {"none", "l+r+dpad_down", "zl+zr+dpad_down"};
        static char lr[128], zlzr[128], note[64];
        snprintf(lr, sizeof lr, "%s + %s + %s", binds_pad_label(PAD_L), binds_pad_label(PAD_R),
                 binds_pad_label(PAD_DPAD_DOWN));
        snprintf(zlzr, sizeof zlzr, "%s + %s + %s", binds_pad_label(PAD_ZL), binds_pad_label(PAD_ZR),
                 binds_pad_label(PAD_DPAD_DOWN));
        const char *names[3] = {menu_text(UI_MENU_OFF), lr, zlzr};
        opt_choice_list("TOTK_FPS_PANIC_PAD", UI_MENU_FPS_PANIC_PAD, combos, names, 3,
                        UI_MENU_FPS_PANIC_PAD_DESC, -1, pad_taken("TOTK_FPS_PANIC_PAD", note, sizeof note));
    }
    row_fps_panic_key();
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
            "FPS_PANIC_PAD", "FPS_PANIC_KEY",
            "COLOR_BYPASS_KEY", "QUICKSAVE_KEY", "QUICKLOAD_KEY", "CURSOR_KEY", "WALK_KEY",
            "HUD_TOGGLE_KEY", "HUD_TOGGLE_PAD", "DOF_MEASURE_KEY", "DOF_MEASURE_PAD", "GLOSS_PICK_KEY", "GLOSS_PICK_PAD",
            "WORLD_LIGHT_KEY", "WORLD_LIGHT_PAD", "ARMOR_NEXT_KEY", "ARMOR_BACK_KEY", "ARMOR_NEXT_PAD", "ARMOR_BACK_PAD",
            "ARMOR_PREV_KEY", "ARMOR_PREV_PAD",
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

// ---- Advanced: how the game's work is spread over the PC, fixes that can be switched off to look for a fault, what helps
// with a report, and the reset of every setting

// How many threads a job gets; not set, the port decides from the number of cores.
static void row_threads(const char *key, UiTextId label, UiTextId desc) {
    Choices list;
    list.add("", menu_text(UI_MENU_AUTO));
    list.add({"1", "2", "4", "6", "8", "12", "16", "24", "32", "48", "64"});
    opt_choice_list(key, label, list.values(), list.names(), list.count(), desc);
}

// The threads that record the game's drawing side by side. They are made at the start, so the note says how many work
// now, which is not what a changed row says.
static void row_replay_workers(void) {
    Choices list;
    list.add("0", menu_text(UI_MENU_OFF));
    list.add({"2", "3", "4", "6", "8", "12", "16"});
    char note[64] = "";
    if (const int now = vk_exec_replay_workers(); now >= 0)
        snprintf(note, sizeof note, menu_text(UI_MENU_REPLAY_WORKERS_NOW),
                 now ? std::to_string(now).c_str() : menu_text(UI_MENU_OFF));
    opt_choice_list("TOTK_REPLAY_WORKERS", UI_MENU_REPLAY_WORKERS, list.values(), list.names(), list.count(),
                    UI_MENU_REPLAY_WORKERS_DESC, -1, *note ? note : nullptr);
}

// A setting that takes any text, as a switch: On writes on_value, and whatever else totk.ini has there is On too.
static void row_set_or_not(const char *key, UiTextId label, UiTextId desc, const char *on_value) {
    Choices list;
    list.add("", menu_text(UI_MENU_OFF));
    list.add(on_value, menu_text(UI_MENU_ON));
    opt_choice_list(key, label, list.values(), list.names(), list.count(), desc, *cfg_value(key) != 0);
}

// The Vulkan SDK is installed: its validation layer is what TOTK_VK_VALIDATION switches on.
static bool validation_layer_present(void) {
    static const bool present = [] {
        uint32_t n = 0;
        if (vkEnumerateInstanceLayerProperties(&n, nullptr) != VK_SUCCESS) return false;
        std::vector<VkLayerProperties> layers(n);
        if (vkEnumerateInstanceLayerProperties(&n, layers.data()) < 0) return false;
        layers.resize(n);
        return std::any_of(layers.begin(), layers.end(), [](const VkLayerProperties &l) {
            return !strcmp(l.layerName, "VK_LAYER_KHRONOS_validation");
        });
    }();
    return present;
}

// Every setting the menu shows back to its default (the environment's keys stay), written to totk.ini.
// Plain C on purpose: tests/settings_menu_test.py compiles this body with the settings.
static void reset_all(void) {
    // Left alone: Dream Home sizes the house save arrays at start, and turning it off with more rooms than the game's
    // own limit costs the rooms past it (its description says so). Its own row still turns it off.
    static const char *const keep[] = {"DREAM_HOME"};
    int metas = 0;
    while (cfg_meta_at(metas)) metas++;
    // cfg_table.c's whole table, however long, then the Controls tab's bindings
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
    opt_toggle("TOTK_SHADER_MEMO", UI_MENU_SHADER_MEMO, UI_MENU_SHADER_MEMO_DESC);
    opt_toggle("TOTK_TEX_MEMO", UI_MENU_TEX_MEMO, UI_MENU_TEX_MEMO_DESC);
    opt_toggle("TOTK_DESC_TEMPLATE", UI_MENU_DESC_TEMPLATE, UI_MENU_DESC_TEMPLATE_DESC);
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
    char dir[512];
    const bool log_there = sysinfo_log_folder(dir, sizeof dir) != 0;
    const std::string record = std::string(log_there ? dir : ".") + "/input-record.txt";   // beside the log
    row_set_or_not("TOTK_INPUT_RECORD", UI_MENU_INPUT_RECORD, UI_MENU_INPUT_RECORD_DESC, record.c_str());
    if (opt_button("##open_log", UI_MENU_OPEN_LOG, UI_MENU_OPEN_LOG_DESC, action_value(log_note, UI_MENU_OPEN_LOG)) &&
        !(log_there && plat_open_folder(dir)))
        action_done(log_note, false);   // a folder that opens says enough
    if (opt_button("##copy_info", UI_MENU_COPY_INFO, UI_MENU_COPY_INFO_DESC, action_value(copy_note, UI_MENU_COPY_INFO_DONE))) {
        std::vector<char> report(16384);
        action_done(copy_note, sysinfo_text(report.data(), report.size()) > 0 && plat_clipboard_set(report.data()));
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
extern "C" int pouch_slots_refused(void);  // pouch_slots.c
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
        {"dropped_items", "TOTK_MORE_DROPPED_ITEMS"},
        {"free_autobuild", "TOTK_FREE_AUTOBUILD"},
        {"autobuild_look", "TOTK_AUTOBUILD_NORMAL_LOOK"},
        {"durability_numbers", "TOTK_DURABILITY_NUMBERS"},
        {"durability_mult", "TOTK_DURABILITY_MULT"},
        {"sword_recharge", "TOTK_SWORD_RECHARGE"},
        {"full_set_bonus", "TOTK_FULL_SET_BONUS"},
        {"map_travel", "TOTK_MAP_TRAVEL"},
        {"auto_attach", "TOTK_AUTO_ATTACH"},
        {"descend", "TOTK_DESCEND"}};
    static int applied[sizeof owned / sizeof *owned] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
    for (size_t i = 0; i < sizeof owned / sizeof *owned; i++) {
        // the built-in Descend runs only where mods.c could store its data and no enabled mod replaces it
        // (mods_exefs.c descend_apply) and the port's own Descend is off (descend.c descend_init, DESCEND_OWN); otherwise its
        // set stays off whatever the row says
        const bool usable = strcmp(owned[i].set, "descend") || (mods_descend_usable() && !descend_own_on());
        // the durability slider's 1 (and an older 0) is the game's wear: its set is off below 1x and at it. The Master
        // Sword's 600 seconds are the game's wait
        const bool on = !strcmp(owned[i].set, "durability_mult")  ? cfg_double(owned[i].key) > 1.0
                        : !strcmp(owned[i].set, "sword_recharge") ? cfg_double(owned[i].key) < 600.0
                                                                  : cfg_bool(owned[i].key) != 0;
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
    int defense = 0, n = 0;
    const char *seen[ARMOR_PARTS * ARMOR_FX];
    char fx_buf[ARMOR_PARTS * ARMOR_FX][48];
    std::string line;
    for (int p = 0; p < ARMOR_PARTS; p++) {
        if (!ss->set.actor[p][0]) continue;
        armor_piece(ss->set.actor[p], &pc[p]);
        if (pc[p].defense > 0) defense += pc[p].defense;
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
    if (std::string bonus = armor_screen::bonus(ss->set.actor); !bonus.empty()) all += " · " + bonus;
    snprintf(out, cap, "%s", all.c_str());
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

static bool armor_ready;   // the pouch is read; asked for as soon as the menu opens, so the rows do not come late

// Armor look (armor_look.c): for each part the piece Link shows, among those he has, with a dye of its own.
static void rows_armor_look(void) {
    if (!armor_look_available()) return;
    opt_group(UI_MENU_GRP_ARMOR_LOOK);
    opt_toggle("TOTK_ARMOR_LOOK", UI_MENU_ARMOR_LOOK, UI_MENU_ARMOR_LOOK_DESC);
    if (!cfg_bool("TOTK_ARMOR_LOOK")) return;
    if (!armor_ready) {
        opt_text(UI_MENU_ARMOR_LOADING, false);
        return;
    }
    ArmorLook look;
    armor_look_get(&look);
    const auto &stock = armor_screen::stock;
    static const char *const ids[ARMOR_PARTS] = {"##look_head", "##look_body", "##look_legs"};
    static const char *const dye_ids[ARMOR_PARTS] = {"##look_dye_head", "##look_dye_body", "##look_dye_legs"};
    const UiTextId parts[ARMOR_PARTS] = {UI_MENU_WARDROBE_HEAD, UI_MENU_WARDROBE_BODY, UI_MENU_WARDROBE_LEGS};
    const UiTextId dye_parts[ARMOR_PARTS] = {UI_MENU_ARMOR_LOOK_DYE_HEAD, UI_MENU_ARMOR_LOOK_DYE_BODY, UI_MENU_ARMOR_LOOK_DYE_LEGS};
    const char *dyes[ARMOR_DYES];
    for (int i = 0; i < ARMOR_DYES; i++) dyes[i] = menu_text((UiTextId)(UI_MENU_DYE_0 + i));
    for (int p = 0; p < ARMOR_PARTS; p++) {
        // a name once, however many copies and star levels of the piece there are
        static std::vector<const char *> actors, names;
        static ArmorPiece gone;   // a look whose piece is no longer in the inventory stays on and in the list
        actors = {"", ARMOR_LOOK_BARE};
        names = {menu_text(UI_MENU_ARMOR_LOOK_WORN), menu_text(UI_MENU_ARMOR_LOOK_BARE)};
        int cur = !look.actor[p][0] ? 0 : !strcmp(look.actor[p], ARMOR_LOOK_BARE) ? 1 : -1;
        for (int i = 0; i < stock.pouch.count; i++) {
            if (stock.pieces[i].slot_tag - 1 != p) continue;
            const char *name = stock.pieces[i].name;
            const bool chosen = !strcmp(look.actor[p], stock.pouch.actor[i]);
            size_t k = 2;
            while (k < names.size() && strcmp(names[k], name)) k++;
            if (k == names.size()) names.push_back(name), actors.push_back(stock.pouch.actor[i]);
            if (chosen) actors[k] = stock.pouch.actor[i], cur = (int)k;
        }
        std::vector<size_t> order(names.size());
        for (size_t k = 0; k < order.size(); k++) order[k] = k;
        std::sort(order.begin() + 2, order.end(), [&](size_t a, size_t b) { return strcmp(names[a], names[b]) < 0; });
        static std::vector<const char *> sorted;
        sorted.clear();
        int at = -1;
        for (size_t k = 0; k < order.size(); k++) {
            sorted.push_back(names[order[k]]);
            if (cur == (int)order[k]) at = (int)k;
        }
        if (at < 0) {
            armor_piece(look.actor[p], &gone);
            at = (int)sorted.size(), sorted.push_back(gone.name);
        }
        const int was = at;
        if ((opt_pick_text(ids[p], menu_text(parts[p]), sorted.data(), (int)sorted.size(), &at, menu_text(UI_MENU_ARMOR_LOOK_PICK_DESC)) ||
             at != was) && at < (int)order.size() && at != was)
            armor_look_set(p, actors[order[at]], -1), armor_look_get(&look);
        if (at < 2) continue;
        static ArmorPiece shown[ARMOR_PARTS];
        static char shown_for[ARMOR_PARTS][ARMOR_ACTOR];
        if (strcmp(shown_for[p], look.actor[p])) {
            snprintf(shown_for[p], ARMOR_ACTOR, "%s", look.actor[p]);
            armor_piece(look.actor[p], &shown[p]);
        }
        if (!shown[p].dyeable) continue;
        int dye = look.dye[p] + 1;   // the list starts with the piece's own color, the game's numbers with the first dye
        if (dye < 0 || dye >= ARMOR_DYES) dye = 0;
        const int dye_was = dye;
        if (opt_pick_text(dye_ids[p], menu_text(dye_parts[p]), dyes, ARMOR_DYES, &dye, menu_text(UI_MENU_ARMOR_LOOK_DYE_DESC)) || dye != dye_was)
            if (dye != dye_was) armor_look_set(p, look.actor[p], dye - 1);
    }
}

// The theme our inventory screens draw with (inv_theme), and the same for the picture and the color behind Link.
static pouch_theme::Theme inventory_theme(void) {
    uint32_t menu[MENU_PALETTE_SLOTS];
    menu_palette_effective(menu);
    return pouch_theme::pick(cfg_value("TOTK_INV_THEME"), cfg_value("TOTK_INV_COLORS"), menu);
}
void pouch_draw::start_page(bool alone) {
    theme = inventory_theme();
    const float fade = cfg_int("TOTK_INV_BG_FADE") / 100.f;
    inv_bg_look(theme.page, theme.veil, fade);
    const int state = alone ? INV_BG_COVER : inv_bg_state();
    if (state == INV_BG_PLAIN) theme = pouch_theme::DARK;
    else if (state == INV_BG_COVER) inv_bg_cover(dl, X0 * 2 + 1280 * S, Y0 * 2 + 720 * S, theme.page, theme.veil, fade, A);
}

static void rows_inventory_look(void) {
    if (!cfg_bool("TOTK_ARMOR_BROWSER")) return;
    opt_group(UI_MENU_GRP_INV_LOOK);
    static const UiTextId themes[] = {UI_MENU_THEME_DEFAULT, UI_MENU_THEME_LIGHT, UI_MENU_INV_THEME_MENU, UI_MENU_THEME_CUSTOM};
    opt_choice("TOTK_INV_THEME", UI_MENU_INV_THEME, themes, 4, UI_MENU_INV_THEME_DESC);
    static const struct { const char *id; UiTextId name, desc; } slots[] = {
        {"##inv_col_page", UI_MENU_COL_BACKGROUND, UI_MENU_INV_COL_PAGE_DESC},
        {"##inv_col_text", UI_MENU_COL_TEXT, UI_MENU_INV_COL_TEXT_DESC},
        {"##inv_col_accent", UI_MENU_COL_ACCENT, UI_MENU_INV_COL_ACCENT_DESC}};
    const pouch_theme::Theme now = inventory_theme();
    uint32_t own[3] = {now.page, now.ink, now.accent};
    for (int i = 0; i < 3; i++) {
        char hex[16];
        if (!opt_color_row(slots[i].id, slots[i].name, slots[i].desc, own[i], hex, sizeof hex) || !menu_palette_parse_one(hex, &own[i])) continue;
        char all[32];
        snprintf(all, sizeof all, "%06x,%06x,%06x", (unsigned)own[0], (unsigned)own[1], (unsigned)own[2]);
        cfg_set("TOTK_INV_COLORS", all);
        cfg_set("TOTK_INV_THEME", "custom");
        opt_save_soon();
    }
    static char files[MENU_BG_MAX_FILES][128];
    static int count = -1;
    if (count < 0) count = menu_bg_list(files, MENU_BG_MAX_FILES);
    const char *vals[MENU_BG_MAX_FILES + 1], *names[MENU_BG_MAX_FILES + 1];
    vals[0] = "off", names[0] = menu_text(UI_MENU_MENU_BG_OFF);
    for (int i = 0; i < count; i++) vals[i + 1] = names[i + 1] = files[i];
    const char *err = inv_bg_error();
    opt_choice_list("TOTK_INV_BG", UI_MENU_MENU_BG, vals, names, count + 1, UI_MENU_INV_BG_DESC, -1,
                    *err ? err : count ? nullptr : menu_text(UI_MENU_MENU_BG_EMPTY));
    opt_slider("TOTK_INV_BG_FADE", UI_MENU_INV_BG_FADE, 0, 90, UI_MENU_INV_BG_FADE_DESC, 5, "%.0f %%");
    if (opt_button("##inv_bg_reload", UI_MENU_MENU_BG_RELOAD, UI_MENU_MENU_BG_RELOAD_DESC)) count = menu_bg_list(files, MENU_BG_MAX_FILES);
}

static void rows_armor_browser(void) {
    opt_toggle("TOTK_ARMOR_BROWSER", UI_MENU_ARMOR_BROWSER, UI_MENU_ARMOR_BROWSER_DESC);
    if (!cfg_bool("TOTK_ARMOR_BROWSER")) return;
    opt_toggle("TOTK_ARMOR_DELETE", UI_MENU_ARMOR_DELETE, UI_MENU_ARMOR_DELETE_DESC);
    if (!armor_ready) {
        opt_text(UI_MENU_ARMOR_LOADING, false);
        return;
    }
    static std::string expanded, query;
    static int armed = -1;   // the entry of the piece whose row was chosen once: the second time takes it out
    static char armed_for[ARMOR_ACTOR];
    static uint64_t armed_at;
    if (armed >= 0 && plat_now_ns() - armed_at > 5000000000ull) armed = -1;
    std::vector<std::string> &pins = armor_screen::favorites();
    static bool complete, save_error;
    static int page;
    const auto &stock = armor_screen::stock;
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
    auto pinned = [&](const std::string &key) { return std::find(pins.begin(), pins.end(), key) != pins.end(); };
    std::vector<int> matches;
    auto needle = wardrobe::fold(query);
    int full = 0;
    for (int i = 0; i < (int)stock.groups.size(); i++) {
        const auto &g = stock.groups[i];
        full += g.complete();
        if ((!complete || g.complete()) && wardrobe::match(g.search, needle) < 10000) matches.push_back(i);
    }
    std::stable_partition(matches.begin(), matches.end(), [&](int i) { return pinned(stock.groups[i].key); });
    static char count[160], number[32];
    snprintf(count, sizeof count, menu_text(UI_MENU_ARMOR_COUNT), stock.pouch.count, stock.pouch.capacity, full, (int)matches.size());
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
        const auto &g = stock.groups[index];
        bool pin = pinned(g.key);
        labels[k] = (pin ? "* " : "") + g.title;
        auto &value = values[k];
        value.clear();
        if (g.key[0] == 's') {
            for (int i : g.best) {
                if (!value.empty()) value += " / ";
                value += i < 0 ? "-" : stock.pieces[i].name;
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
            save_error = !armor_screen::favorites_save();
            if (!pin) page = 0;
        }
        for (int i : g.items) {
            const auto &pc = stock.pieces[i];
            auto &line = details[i];
            line = pc.name;
            for (int j = 1; j < pc.rank && j <= 4; j++) line += "*";
            char buf[96];
            if (pc.defense >= 0) {
                snprintf(buf, sizeof buf, menu_text(UI_MENU_ARMOR_DEFENSE), pc.defense);
                line += std::string(" · ") + buf;
            }
            for (int j = 0; j < pc.nfx; j++) line += std::string(" · ") + armor_fx_text(pc.fx[j], buf, sizeof buf);
            if (!cfg_bool("TOTK_ARMOR_DELETE")) {
                opt_text_str(line.c_str(), false);
                continue;
            }
            const int entry = stock.pouch.entry[i];
            const char *actor = stock.pouch.actor[i];
            const bool worn = std::find(stock.pouch.worn_entry, stock.pouch.worn_entry + ARMOR_PARTS, entry) != stock.pouch.worn_entry + ARMOR_PARTS;
            const bool sure = armed == entry && !strcmp(armed_for, actor);
            char row[48];
            snprintf(row, sizeof row, "##wardrobe_delete_%d", entry);
            if (worn) opt_disable_next(UI_MENU_ARMOR_DELETE_WORN);
            if (opt_text_row(row, line.c_str(), menu_text(sure ? UI_MENU_ARMOR_DELETE_SURE : UI_MENU_ARMOR_DELETE_ROW), nullptr,
                             menu_text(UI_MENU_ARMOR_DELETE_ROW_DESC), false) != 2 || worn)
                continue;
            if (sure) armor_pouch_delete(entry, actor), armed = -1;
            else armed = entry, armed_at = plat_now_ns(), snprintf(armed_for, sizeof armed_for, "%s", actor);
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
    // Master Sword recharge (runtime/sword_recharge.c): the slider moves in steps of 5, a typed value is any whole second
    if (rt_patch_set("sword_recharge") >= 0)
        opt_slider("TOTK_SWORD_RECHARGE", UI_MENU_SWORD_RECHARGE, 5, 600, UI_MENU_SWORD_RECHARGE_DESC, 5, "%.0f s");
    // The save's pouches get their length at start (pouch_slots.c), so this never switches in a running world.
    if (pouch_slots_refused()) {
        opt_disable_next_text("");
        opt_toggle_text("##pouch_slots_off", menu_text(UI_MENU_POUCH_SLOTS), menu_text(UI_MENU_POUCH_SLOTS_REFUSED), false);
    } else if (rt_patch_set("pouch_slots") >= 0) {
        opt_toggle("TOTK_POUCH_SLOTS", UI_MENU_POUCH_SLOTS, UI_MENU_POUCH_SLOTS_DESC);
    }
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
    opt_toggle("TOTK_SAVE_MANUAL_HISTORY", UI_MENU_SAVE_MANUAL_HISTORY, UI_MENU_SAVE_MANUAL_HISTORY_DESC);
    {
        static SaveHistoryEntry hist[SAVE_HISTORY_MAX_ENTRIES];
        static const char *labels[SAVE_HISTORY_MAX_ENTRIES];
        static char shown[SAVE_HISTORY_MAX_ENTRIES][96];
        static uint32_t seen_gen = ~0u;
        static int hist_n = 0, hist_sel = 0;
        uint32_t gen = save_history_generation();
        if (gen != seen_gen) {
            hist_n = save_history_list(hist, SAVE_HISTORY_MAX_ENTRIES);
            for (int i = 0; i < hist_n; i++) {
                snprintf(shown[i], sizeof shown[i], "%s%s%s",
                         hist[i].created_utc[0] ? hist[i].created_utc : hist[i].id,
                         hist[i].game_version[0] ? " (" : "",
                         hist[i].game_version[0] ? hist[i].game_version : "");
                if (hist[i].game_version[0]) strncat(shown[i], ")", sizeof shown[i] - strlen(shown[i]) - 1);
                labels[i] = shown[i];
            }
            if (hist_sel >= hist_n) hist_sel = 0;
            seen_gen = gen;
        }
        if (hist_n > 0) {
            opt_pick_text("##save_history_pick", menu_text(UI_MENU_SAVE_HISTORY_PICK), labels, hist_n, &hist_sel,
                          menu_text(UI_MENU_SAVE_HISTORY_PICK_DESC));
            if (rt_game_version != 143) opt_disable_next(UI_MENU_QUICKSAVE_V143);
            if (opt_button("##save_history_load", UI_MENU_SAVE_HISTORY_LOAD, UI_MENU_SAVE_HISTORY_LOAD_DESC)) {
                char verified[1024];
                if (save_history_verified(hist[hist_sel].id, verified, sizeof verified)) {
                    menu_set_open(false);
                    quicksave_request_load_dir(verified);
                } else menu_toast(UI_QS_LOAD_FAILED, 3500);
            }
        } else {
            opt_text(UI_MENU_SAVE_HISTORY_EMPTY);
        }
    }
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
    opt_toggle("TOTK_MIRROR_WORLD", UI_MENU_MIRROR_WORLD, UI_MENU_MIRROR_WORLD_DESC);
    opt_toggle("TOTK_SKIP_BLOOD_MOON", UI_MENU_SKIP_BLOOD_MOON, UI_MENU_SKIP_BLOOD_MOON_DESC);
    opt_slider("TOTK_MAP_FOG", UI_MENU_MAP_FOG, 0, 100, UI_MENU_MAP_FOG_DESC, 5, "%.0f %%");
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

    // Places not found yet, on the game's map (runtime/map_hints.c). Greyed until the companion has written the list.
    if (map_hints_available()) {
        static const UiTextId modes[] = {UI_MENU_MAP_HINTS_OFF, UI_MENU_MAP_HINTS_FUZZY, UI_MENU_MAP_HINTS_EXACT};   // in cfg_table.c's order
        opt_choice("TOTK_MAP_HINTS", UI_MENU_MAP_HINTS, modes, 3, UI_MENU_MAP_HINTS_DESC);
        if (strcmp(cfg_value("TOTK_MAP_HINTS"), "off")) {
            opt_toggle("TOTK_MAP_HINTS_KOROKS", UI_MENU_MAP_HINTS_KOROKS, UI_MENU_MAP_HINTS_KIND_DESC);
            opt_toggle("TOTK_MAP_HINTS_SHRINES", UI_MENU_MAP_HINTS_SHRINES, UI_MENU_MAP_HINTS_KIND_DESC);
            opt_toggle("TOTK_MAP_HINTS_CAVES", UI_MENU_MAP_HINTS_CAVES, UI_MENU_MAP_HINTS_KIND_DESC);
            opt_toggle("TOTK_MAP_HINTS_BOSSES", UI_MENU_MAP_HINTS_BOSSES, UI_MENU_MAP_HINTS_KIND_DESC);
            opt_toggle("TOTK_MAP_HINTS_CHESTS", UI_MENU_MAP_HINTS_CHESTS, UI_MENU_MAP_HINTS_KIND_DESC);
        }
    } else {
        opt_disable_next_text("");
        opt_toggle_text("##map_hints_off", menu_text(UI_MENU_MAP_HINTS), menu_text(UI_MENU_MAP_HINTS_NO_LIST), false);
    }

    rows_teleport();

    opt_group(UI_MENU_GRP_QOL_BUILDING);
    opt_toggle("TOTK_ULTRAHAND_PARTS", UI_MENU_QOL_ULTRAHAND, UI_MENU_QOL_ULTRAHAND_DESC);
    if (rt_patch_set("dropped_items") >= 0)
        opt_toggle("TOTK_MORE_DROPPED_ITEMS", UI_MENU_QOL_DROPPED_ITEMS, UI_MENU_QOL_DROPPED_ITEMS_DESC);
    if (rt_patch_set("free_autobuild") >= 0)
        opt_toggle("TOTK_FREE_AUTOBUILD", UI_MENU_QOL_FREE_AUTOBUILD, UI_MENU_QOL_FREE_AUTOBUILD_DESC);
    if (rt_patch_set("autobuild_look") >= 0)
        opt_toggle("TOTK_AUTOBUILD_NORMAL_LOOK", UI_MENU_QOL_AUTOBUILD_LOOK, UI_MENU_QOL_AUTOBUILD_LOOK_DESC);
    if (glue_hide_supported()) {
        opt_toggle("TOTK_GLUE_HIDE", UI_MENU_QOL_GLUE_HIDE, UI_MENU_QOL_GLUE_HIDE_DESC);
        if (cfg_bool("TOTK_GLUE_HIDE")) opt_toggle("TOTK_GLUE_IN_ULTRAHAND", UI_MENU_QOL_GLUE_SHOW, UI_MENU_QOL_GLUE_SHOW_DESC);
    }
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
    static const UiTextId text_speed[] = {UI_MENU_TEXT_SPEED_GAME, UI_MENU_TEXT_SPEED_2X, UI_MENU_TEXT_SPEED_4X, UI_MENU_TEXT_SPEED_INSTANT};
    opt_choice("TOTK_TEXT_SPEED", UI_MENU_TEXT_SPEED, text_speed, 4, UI_MENU_TEXT_SPEED_DESC);

    opt_group(UI_MENU_GRP_QOL_VISUAL_CLUTTER);
    opt_toggle("TOTK_HIDE_DIALOGUE_HINT", UI_MENU_HIDE_DIALOGUE_HINT, UI_MENU_HIDE_DIALOGUE_HINT_DESC);
    opt_toggle("TOTK_HIDE_ITEM_SPARKLE", UI_MENU_HIDE_ITEM_SPARKLE, UI_MENU_HIDE_ITEM_SPARKLE_DESC);

    // single HUD elements (rom_made.c hidden_elements), applied to the UI layout archive at the next start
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

    // popups: the two currencies by patch set (gfx_present.c patches_follow), the whole windows by the layout edit
    opt_group(UI_MENU_GRP_PICKUP_POPUPS);
    if (rt_patch_set("hide_rupee_popup") >= 0)
        opt_toggle("TOTK_HIDE_RUPEE_POPUP", UI_MENU_HIDE_RUPEE_POPUP, UI_MENU_HIDE_RUPEE_POPUP_DESC);
    if (rt_patch_set("hide_poe_popup") >= 0)
        opt_toggle("TOTK_HIDE_POE_POPUP", UI_MENU_HIDE_POE_POPUP, UI_MENU_HIDE_POE_POPUP_DESC);
    opt_toggle("TOTK_HUD_HIDE_PICKUP", UI_MENU_HUD_HIDE_PICKUP, UI_MENU_HUD_HIDE_PICKUP_DESC);
    opt_toggle("TOTK_HUD_HIDE_COUNTER", UI_MENU_HUD_HIDE_COUNTER, UI_MENU_HUD_HIDE_COUNTER_DESC);
    opt_end();
}

// Inventory+: every inventory option on one page under one switch (TOTK_INVENTORY_PLUS; cfg.c INVENTORY reads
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
        rows_inventory_look();
        rows_armor_look();   // and the next: the Gear page takes the rows from the one to the other (menu_dock.inc)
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
    UI_MENU_TAB_MODS,     UI_MENU_ZGW_PAGE, UI_MENU_TAB_TEXPACKS,    UI_MENU_TAB_AUTOBUILD, UI_MENU_TAB_AMIIBO,    UI_MENU_TAB_ACTORS,
    UI_MENU_TAB_OUTFITS,
    UI_MENU_TAB_ACHIEVEMENTS,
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

// ---- ZGW's page (opened from ZGW's row on Mods): its patches and choices in groups. The texts of the port's own
// code patches, by ModPatch.code
static const struct { UiTextId label, desc; } code_patch_texts[] = {
    {},
    {UI_MENU_MODS_POSE_WHEEL, UI_MENU_MODS_POSE_WHEEL_DESC},
    {UI_MENU_MODS_POSE_PLAY, UI_MENU_MODS_POSE_PLAY_DESC},
    {UI_MENU_MODS_FACE_PLAY, UI_MENU_MODS_FACE_PLAY_DESC},
    {UI_MENU_MODS_AUTO_GEAR, UI_MENU_MODS_AUTO_GEAR_DESC},
    {UI_MENU_MODS_AUTO_HOOD, UI_MENU_MODS_AUTO_HOOD_DESC},
    {UI_MENU_MODS_IDLE_POSES, UI_MENU_MODS_IDLE_POSES_DESC},
    {UI_MENU_MODS_ZORA_WATERFALL, UI_MENU_MODS_ZORA_WATERFALL_DESC},
    {UI_MENU_MODS_NEW_CLOTHES, UI_MENU_MODS_NEW_CLOTHES_DESC},
};
static_assert(sizeof code_patch_texts / sizeof *code_patch_texts == MOD_PATCH_MASKS);

// The switch of patch k of mod i. prefix: "Patch: " before its name, as the mods list shows it; the ZGW page, all
// patches, leaves it out.
static void patch_row(int i, int k, bool prefix) {
    const ModPatch *p = &mods_at(i)->patches[k];
    char pid[32], label[320];
    snprintf(pid, sizeof pid, "##modpatch%d_%d", i, k);
    const char *name = p->code ? menu_text(code_patch_texts[p->code].label) : p->label;
    if (prefix) snprintf(label, sizeof label, menu_text(UI_MENU_MODS_PATCH), name);
    else snprintf(label, sizeof label, "%s", name);
    bool stale = p->state == MOD_PATCH_STALE;
    if (stale) opt_disable_next(UI_MENU_MODS_PATCH_STALE);
    const char *desc = p->desc[0] ? p->desc : menu_text(p->code ? code_patch_texts[p->code].desc : p->cel_off ? UI_MENU_MODS_PATCH_CEL_OFF : UI_MENU_MODS_PATCH_DESC);
    if (opt_toggle_text(pid, label, desc, p->state == MOD_PATCH_ON) && !stale) {
        mods_set_patch(i, k, p->state != MOD_PATCH_ON);
        opt_save_soon();
    }
}

// Zelda's own right arm (installer/core/modparts.py ZgwArm): four patches of the group zgw-arm, of which one at most is
// on, so one choice: Off or one of them. A choice switches that one on and the others off, for the next start.
static void zgw_arm_row(int i) {
    static const char *const ids[] = {"zgw-arm", "zgw-arm-rings", "zgw-arm-tattoos", "zgw-arm-rings-tattoos"};
    static const UiTextId kinds[] = {UI_MENU_ZGW_ARM_PLAIN, UI_MENU_ZGW_ARM_RINGS, UI_MENU_ZGW_ARM_TATTOOS, UI_MENU_ZGW_ARM_BOTH};
    const ModInfo *m = mods_at(i);
    int at[4], shown[5], n = 1, cur = 0;
    const char *names[5] = {menu_text(UI_MENU_OFF)};
    for (int v = 0; v < 4; v++) {
        at[v] = -1;
        for (int k = 0; k < m->patch_count; k++)
            if (!strcmp(m->patches[k].group, "zgw-arm") && !strcmp(m->patches[k].id, ids[v]) &&
                m->patches[k].state != MOD_PATCH_STALE)
                at[v] = k;
        if (at[v] < 0) continue;
        if (m->patches[at[v]].state == MOD_PATCH_ON) cur = n;   // the highest one on serves (mods_patches.c)
        shown[n] = v;
        names[n++] = menu_text(kinds[v]);
    }
    if (n == 1) {
        opt_text(UI_MENU_ZGW_ARM_MISSING);
        return;
    }
    if (opt_pick_text("##zgw_arm", menu_text(UI_MENU_ZGW_ARM), names, n, &cur, menu_text(UI_MENU_ZGW_ARM_DESC))) {
        for (int c = 1; c < n; c++) mods_set_patch(i, at[shown[c]], c == cur);
        opt_save_soon();
    }
}

// ZGW's headgear without its masks (zgw_masks.c): many switches, so they are listed under a row that opens
static void zgw_mask_rows(int i) {
    static bool open;
    const ModInfo *m = mods_at(i);
    int masks = 0, on = 0;
    for (int k = 0; k < m->patch_count; k++)
        if (m->patches[k].code >= MOD_PATCH_MASKS) masks++, on += m->patches[k].state == MOD_PATCH_ON;
    if (!masks) return;
    char count[32];
    snprintf(count, sizeof count, "%d / %d", on, masks);
    int s = opt_text_row("##modmasks", menu_text(UI_MENU_MODS_MASKS), count, nullptr, menu_text(UI_MENU_MODS_MASKS_DESC), false);
    if (s == 2 || (s == 1 && !open) || (s == -1 && open)) open = !open;
    for (int k = 0; open && k < m->patch_count; k++) {
        const ModPatch *p = &m->patches[k];
        if (p->code < MOD_PATCH_MASKS) continue;
        char pid[32], name[200], row[220];
        snprintf(pid, sizeof pid, "##modpatch%d_%d", i, k);
        snprintf(name, sizeof name, menu_text(UI_MENU_MODS_NO_MASK), zgw_masks[p->code - MOD_PATCH_MASKS].name);
        snprintf(row, sizeof row, "    %s", name);
        if (opt_toggle_text(pid, row, menu_text(UI_MENU_MODS_NO_MASK_DESC), p->state == MOD_PATCH_ON)) {
            mods_set_patch(i, k, p->state != MOD_PATCH_ON);
            opt_save_soon();
        }
    }
}

static void tab_zgw(float scale) {
    opt_begin("##zgw", scale);
    const int i = mods_code_patch_row();
    if (i < 0) {
        opt_text(UI_MENU_ZGW_NONE);
        opt_end();
        return;
    }
    const ModInfo *m = mods_at(i);
    opt_group(UI_MENU_ZGW_GRP_ARM);
    zgw_arm_row(i);
    static const struct { UiTextId title; int codes[4]; } groups[] = {
        {UI_MENU_ZGW_GRP_POSES, {MOD_PATCH_POSE_WHEEL, MOD_PATCH_POSE_PLAY, MOD_PATCH_FACE_PLAY, MOD_PATCH_IDLE_POSES}},
        {UI_MENU_ZGW_GRP_GEAR, {MOD_PATCH_AUTO_GEAR, MOD_PATCH_AUTO_HOOD, MOD_PATCH_NEW_CLOTHES}},
        {UI_MENU_ZGW_GRP_WORLD, {MOD_PATCH_ZORA_WATERFALL}},
    };
    for (const auto &g : groups) {
        opt_group(g.title);
        for (int code : g.codes)
            for (int k = 0; code && k < m->patch_count; k++)
                if (m->patches[k].code == code) patch_row(i, k, false);
        if (g.title == UI_MENU_ZGW_GRP_GEAR) zgw_mask_rows(i);
    }
    // World and look, continued: the other patches the setup made from ZGW (its Zelda for cel shading off), the
    // winning one first, and the mimic chests
    for (int k = m->patch_count - 1; k >= 0; k--)
        if (!m->patches[k].code && strcmp(m->patches[k].group, "zgw-arm")) patch_row(i, k, false);
    static const UiTextId names[] = {UI_MENU_ZGW_MIMICS_NORMAL, UI_MENU_ZGW_MIMICS_FEWER, UI_MENU_ZGW_MIMICS_MORE, UI_MENU_OFF};
    opt_choice("TOTK_ZGW_MIMICS", UI_MENU_ZGW_MIMICS, names, 4, UI_MENU_ZGW_MIMICS_DESC);
    if (mods_changed()) opt_text(UI_MENU_AFTER_RESTART);
    opt_end();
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
    const int n = mods_count();
    if (!n) opt_text(UI_MENU_MODS_NONE);
    // Every row says "after restart" once the next start would be another than this one: a switch or a place in the order
    // can change which mod wins for all of them.
    const char *after = mods_changed() ? menu_text(UI_MENU_AFTER_RESTART) : nullptr;
    const auto row_id = [](int place) { return "##mod" + std::to_string(place); };
    for (int i = 0; i < n; i++) {
        const ModInfo *m = mods_at(i);
        const bool unused = m->enabled && m->problem != MOD_OK;
        const int did = opt_text_row(row_id(i).c_str(), m->name, menu_text(m->enabled ? UI_MENU_ON : UI_MENU_OFF),
                                     unused ? menu_text(UI_MENU_MODS_UNUSED) : after, mod_description(*m).c_str(), true);
        const int step = did == 3 ? -1 : did == 4 ? 1 : 0;   // up, down
        if (step && i + step >= 0 && i + step < n) {
            mods_move(i, step);
            opt_focus_key(row_id(i + step).c_str());   // the cursor goes with it
            opt_save_soon();
            continue;   // another mod is in this place now; what belongs under it comes with the next picture
        }
        if (did && !step) {
            mods_set_enabled(i, !m->enabled);
            opt_save_soon();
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
        // A mod whose code the port cannot run is off as a whole. This switch uses its other files all the same;
        // TOTK_MODS_WITHOUT_CODE does that for every mod, and then there is nothing to switch here.
        if (m->unsupported || m->code[0]) {
            const bool for_all = cfg_bool("TOTK_MODS_WITHOUT_CODE") != 0;
            char label[320];
            snprintf(label, sizeof label, menu_text(UI_MENU_MODS_WITHOUT_CODE), m->name);
            if (for_all) opt_disable_next(UI_MENU_MODS_WITHOUT_CODE_ALL);
            const bool pressed = opt_toggle_text(("##modnc" + std::to_string(i)).c_str(), label,
                                                 menu_text(UI_MENU_MODS_WITHOUT_CODE_DESC), for_all || m->no_code);
            if (pressed && !for_all) {
                mods_set_no_code(i, !m->no_code);
                opt_save_soon();
            }
        }
        // under a mod the setup made patches for (mods_patches.c): each patch's switch, the winning one first. ZGW's
        // own (its file patches, the port's code for it, its choices) are on their page instead (tab_zgw), opened here.
        if (i == mods_code_patch_row()) {
            char zid[32];
            snprintf(zid, sizeof zid, "##zgwpage%d", m->id);
            if (opt_text_row(zid, menu_text(UI_MENU_ZGW_PAGE), "\xE2\x80\xBA", nullptr, menu_text(UI_MENU_ZGW_PAGE_DESC), false) == 2)
                go_to(TAB_ZGW, "##zgw_arm");
            continue;
        }
        for (int k = m->patch_count - 1; k >= 0; k--)
            if (!m->patches[k].code) patch_row(i, k, true);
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
    // What this start asked of the texture heap against what it got (heap_growth.c res_tex_heap_status): a pack that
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
    case TAB_ZGW: tab_zgw(scale); break;
    case TAB_TEXPACKS: tab_texpacks(scale); break;
    case TAB_AUTOBUILD: tab_autobuild(scale); break;
    case TAB_OUTFITS: tab_outfits(scale); break;
    case TAB_ACHIEVEMENTS: tab_achievements(scale); break;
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

// Something still has to be done after the menu closes: write totk.ini (opt_save_tick, matl_save_tick) or start on the
// folders of the next start (folders_tick).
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

// The list of settings this player knows (ui/new_settings.h), seen-settings.txt next to the program: read at the first
// picture, whether the menu opens or not, so that the next update has something to compare with. Written once the rows in
// view have been seen, half a second after the last of them, or when the menu closes.
static void new_settings_tick(bool open) {
    static std::string path;
    static bool read, keep;
    static unsigned version;
    static uint64_t since;
    if (!read) {
        read = true;
        char exe[PLAT_PATH_MAX];
        char *cut = plat_exe_path(exe, sizeof exe) ? plat_last_sep(exe) : nullptr;
        if (!cut) return;
        path = std::string(exe, cut + 1) + "seen-settings.txt";
        uint64_t size = 0;
        uint8_t *data = plat_file_read(path.c_str(), &size);
        if (!data && plat_file_size(path.c_str()) > 0) {   // there, but not to be read now: no marks, and it stays as it is
            rt_log("menu: cannot read %s; new settings are not marked", path.c_str());
            return;
        }
        g_new_settings.load({(const char *)data, data ? (size_t)size : 0});
        free(data);
        keep = true;
    }
    if (!open) g_new_settings.leave_page();
    if (!keep || !g_new_settings.unsaved()) return;
    const uint64_t now = plat_now_ns();
    if (version != g_new_settings.version()) version = g_new_settings.version(), since = now;
    if (open && now - since < 500000000ull) return;
    const std::string text = g_new_settings.text();
    if (!plat_file_write_atomic(path.c_str(), text.data(), text.size())) {
        keep = false;
        rt_log("menu: cannot write %s; the settings seen now are marked again at the next start", path.c_str());
    }
    g_new_settings.saved();
}

#include "ui/menu_perf.inc"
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
    if (menu_is_open()) ImGui::BringWindowToDisplayBack(ImGui::GetCurrentWindow());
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

// ---- framing help while the free camera flies: the guide lines of TOTK_FREECAM_GUIDES and, with a crop set, the part
// of the picture a photo keeps (screenshot.c), the rest darkened. Never in the photo itself, clean or not.
static bool guides_live(void) {
    if (freecam_state() != FREECAM_MOVE || screenshot_taking()) return false;
    return strcmp(cfg_value("TOTK_FREECAM_GUIDES"), "off") || strcmp(cfg_value("TOTK_SCREENSHOT_CROP"), "off");
}

static void guides_draw(const MenuTarget *t, float scale) {
    if (menu_is_open() || !guides_live()) return;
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
// use shows the RomFS files it serves (rom_mods.c counts, as the Mods tab's rows do); a switched-on mod the scan left off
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

// In the place of the picture while a benchmark runs, for who does not want to see where it leads (TOTK_BENCH_HIDE).
static bool bench_cover_live(void) { return !menu_is_open() && bench_is_active() && cfg_bool("TOTK_BENCH_HIDE"); }
static void bench_cover_draw(const MenuTarget *t, float scale) {
    if (!bench_cover_live()) return;
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    const ImVec2 all((float)t->width, (float)t->height), bar(all.x * .4f, 6 * scale), at((all.x - bar.x) / 2, all.y / 2);
    char text[2][96];
    snprintf(text[0], sizeof text[0], "%s   %.0f / %.0f s", menu_text(UI_MENU_DOCK_GRP_BENCHMARK), bench_elapsed_s(), bench_target_s());
    snprintf(text[1], sizeof text[1], "Ctrl+F11: %s", menu_text(UI_MENU_BENCH_STOP));
    dl->AddRectFilled(ImVec2(0, 0), all, IM_COL32(12, 14, 18, 255));
    dl->AddRectFilled(at, ImVec2(at.x + bar.x, at.y + bar.y), IM_COL32(48, 52, 62, 255), bar.y / 2);
    dl->AddRectFilled(at, ImVec2(at.x + bar.x * (float)bench_progress(), at.y + bar.y), IM_COL32(225, 230, 238, 255), bar.y / 2);
    for (int i = 0; i < 2; i++) {
        const ImVec2 size = ImGui::CalcTextSize(text[i]);
        dl->AddText(ImVec2((all.x - size.x) / 2, i ? at.y + bar.y + 12 * scale : at.y - size.y - 12 * scale),
                    i ? IM_COL32(150, 156, 168, 255) : IM_COL32(225, 230, 238, 255), text[i]);
    }
}

static void mods_overlay_draw(const MenuTarget *t, float scale) {
    if (menu_is_open() || !mods_overlay_live()) return;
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
ImDrawList *inv_draw_list(void) { return photo_draw_list(g_inv_list); }

// The pin keys and the pinned parts, beside the way to our armor screen in the strip under the pouch grid.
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

// Look mode's keys, in the middle of the lower edge, until the player has seen them for a while.
static void look_draw(const MenuTarget *t) {
    if (!inv_look_hint()) return;
    const float s = fminf(t->width / 1920.f, t->height / 1080.f);
    UiTextId ids[8];
    int n = 0;
    ids[n++] = UI_MENU_LOOK_TURN, ids[n++] = UI_MENU_LOOK_MOVE, ids[n++] = UI_MENU_LOOK_ZOOM;
    ids[n++] = inv_look_base() == LOOK_BASE_ITEM ? UI_MENU_LOOK_WHOLE : UI_MENU_LOOK_ITEM;
    if (armor_preview_held() || inv_look_compare()) ids[n++] = UI_MENU_LOOK_COMPARE;
    ids[n++] = UI_MENU_LOOK_RESET, ids[n++] = UI_MENU_LOOK_KEEP, ids[n++] = UI_MENU_LOOK_BACK;
    ImFont *font = ImGui::GetFont();
    float size = 27*s, gap = 34*s, w = 0;
    for (int i = 0; i < n; i++) w += font->CalcTextSizeA(size, FLT_MAX, 0, menu_text(ids[i])).x + (i ? gap : 0);
    const float room = t->width - 80*s;
    if (w > room) size *= room/w, gap *= room/w, w = room;
    float x = (t->width - w)*.5f;
    const float y = (t->height + 1080*s)*.5f - 72*s;
    auto *dl = inv_draw_list();
    dl->AddRectFilled(ImVec2(x - 24*s, y), ImVec2(x + w + 24*s, y + 54*s), IM_COL32(16, 29, 34, 225), 12*s);
    for (int i = 0; i < n; i++) {
        const char *str = menu_text(ids[i]);
        dl->AddText(font, size, ImVec2(x, y + (54*s - size)*.5f), IM_COL32(253, 218, 136, 255), str);
        x += font->CalcTextSizeA(size, FLT_MAX, 0, str).x + gap;
    }
}

// In the game's own armor grid: the key that goes to our screen, in the strip under it.
static void armor_grid_hint(const MenuTarget *t) {
    const float s = fminf(t->width / 1920.f, t->height / 1080.f);
    const float x = (t->width - 1920*s)*.5f + 74*s, y = (t->height - 1080*s)*.5f + 1019*s;
    const char *text = menu_text(UI_MENU_WARDROBE_OPEN);
    ImFont *font = ImGui::GetFont();
    float size = 27*s, w = font->CalcTextSizeA(size, FLT_MAX, 0, text).x;
    if (w > 228*s) size *= 228*s/w;
    auto *dl = inv_draw_list();
    dl->AddRectFilled(ImVec2(x, y), ImVec2(x + 266*s, y + 54*s), IM_COL32(16, 29, 34, 255), 12*s);
    dl->AddText(font, size, ImVec2(x + 20*s, y + (54*s - size)*.5f), IM_COL32(253, 218, 136, 255), text);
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

// Places not found yet on the game's map while D-pad Down is held (runtime/map_hints.c): a circle or a dot for each, the
// name of the one under the map's cursor, and the counts of the region under it.
static void map_hints_draw(const MenuTarget *t) {
    static MapHintDot dots[1024];
    int mode = MH_MODE_OFF;
    float alpha = 0.0f;
    char hovered[64] = "";
    MapHintRegionStats reg = {0};
    int n = map_hints_snapshot(&mode, &alpha, dots, (int)(sizeof dots / sizeof *dots), hovered, sizeof hovered, &reg);
    if (mode == MH_MODE_OFF || alpha <= 0.005f) return;

    float r[4] = {0, 0, 1, 1};
    if (!gfx_picture_rect(r) || r[2] <= 0 || r[3] <= 0) r[0] = r[1] = 0, r[2] = r[3] = 1;
    const float pw = r[2] * t->width, ph = r[3] * t->height, x0 = r[0] * t->width, y0 = r[1] * t->height;
    const float px_scale = ph / 1080.f;
    ImDrawList *dl = ImGui::GetForegroundDrawList();

    static const uint8_t rgb[MH_KIND_COUNT][3] = {
        {178, 234, 130},   // Korok: soft pale green
        {255, 198,  72},   // Shrine: warm amber
        {104, 212, 240},   // Cave/Well: cool cyan
        {238,  88,  88},   // Mini-boss: crimson
        {214, 214, 224},   // Chest: pale silver
    };

    dl->PushClipRect(ImVec2(x0 + (0.5f - 900.f / 1920.f) * pw, y0 + (0.5f - 468.f / 1080.f) * ph),
                     ImVec2(x0 + (0.5f + 877.f / 1920.f) * pw, y0 + (0.5f + 468.f / 1080.f) * ph), true);
    for (int i = 0; i < n; i++) {
        const float cx = x0 + (0.5f + dots[i].lx / 1920.f) * pw;
        const float cy = y0 + (0.5f - dots[i].ly / 1080.f) * ph;
        const uint8_t *col = rgb[dots[i].kind < MH_KIND_COUNT ? dots[i].kind : 0];
        if (mode == MH_MODE_FUZZY) {
            const float rad = dots[i].radius * px_scale;
            dl->AddCircleFilled(ImVec2(cx, cy), rad, IM_COL32(col[0], col[1], col[2], (int)(52.f * alpha)), 28);
            dl->AddCircle(ImVec2(cx, cy), rad, IM_COL32(col[0], col[1], col[2], (int)(175.f * alpha)), 28, fmaxf(1.5f, 2.f * px_scale));
        } else {
            const float sz = 9.f * px_scale;
            dl->AddCircleFilled(ImVec2(cx, cy), sz + 2.f * px_scale, IM_COL32(12, 16, 20, (int)(190.f * alpha)), 16);
            dl->AddCircleFilled(ImVec2(cx, cy), sz, IM_COL32(col[0], col[1], col[2], (int)(245.f * alpha)), 16);
            dl->AddCircle(ImVec2(cx, cy), sz, IM_COL32(255, 255, 255, (int)(210.f * alpha)), 16, fmaxf(1.f, 1.5f * px_scale));
        }
    }
    dl->PopClipRect();

    ImFont *font = ImGui::GetFont();
    const float fs = ImGui::GetFontSize() * 0.85f;
    // Hover tooltip near the centre map cursor.
    if (hovered[0]) {
        ImVec2 ts = font->CalcTextSizeA(fs, FLT_MAX, 0, hovered);
        float pad = 8.f * px_scale;
        float tx = x0 + pw * 0.5f - ts.x * 0.5f;
        float ty = y0 + ph * 0.5f - ts.y - 26.f * px_scale;
        dl->AddRectFilled(ImVec2(tx - pad, ty - pad * 0.6f), ImVec2(tx + ts.x + pad, ty + ts.y + pad * 0.6f),
                          IM_COL32(14, 18, 24, (int)(215.f * alpha)), 6.f * px_scale);
        dl->AddText(font, fs, ImVec2(tx, ty), IM_COL32(244, 246, 250, (int)(255.f * alpha)), hovered);
    }

    // Per-region completion readout in the top-right corner (unlocked towers only).
    if (reg.valid && reg.unlocked) {
        static const UiTextId names[MH_KIND_COUNT] = {UI_MENU_MAP_HINTS_KOROKS, UI_MENU_MAP_HINTS_SHRINES, UI_MENU_MAP_HINTS_CAVES,
                                                      UI_MENU_MAP_HINTS_BOSSES, UI_MENU_MAP_HINTS_CHESTS};
        char hdr[128];
        if (reg.complete) snprintf(hdr, sizeof hdr, "%s: %s", reg.name, menu_text(UI_MENU_MAP_HINTS_COMPLETE));
        else snprintf(hdr, sizeof hdr, "%s", reg.name);
        float max_w = font->CalcTextSizeA(fs, FLT_MAX, 0, hdr).x;
        char lines[MH_KIND_COUNT][64];
        int nlines = 0;
        for (int k = 0; k < MH_KIND_COUNT; k++) {
            if (!reg.enabled[k] || reg.total[k] <= 0) continue;
            snprintf(lines[nlines], sizeof lines[nlines], "%s: %d / %d", menu_text(names[k]), reg.done[k], reg.total[k]);
            float lw = font->CalcTextSizeA(fs * 0.9f, FLT_MAX, 0, lines[nlines]).x;
            if (lw > max_w) max_w = lw;
            nlines++;
        }
        float pad = 12.f * px_scale;
        float lh = fs * 1.15f;
        float box_w = max_w + pad * 2.f;
        float box_h = pad * 2.f + lh + nlines * (fs * 1.05f);
        float bx = x0 + pw - box_w - 36.f * px_scale;
        float by = y0 + 72.f * px_scale;
        ImU32 bg = reg.complete ? IM_COL32(34, 58, 86, (int)(210.f * alpha)) : IM_COL32(16, 20, 26, (int)(205.f * alpha));
        ImU32 bd = reg.complete ? IM_COL32(116, 174, 232, (int)(220.f * alpha)) : IM_COL32(205, 188, 146, (int)(170.f * alpha));
        dl->AddRectFilled(ImVec2(bx, by), ImVec2(bx + box_w, by + box_h), bg, 8.f * px_scale);
        dl->AddRect(ImVec2(bx, by), ImVec2(bx + box_w, by + box_h), bd, 8.f * px_scale, 0, fmaxf(1.f, 1.5f * px_scale));
        dl->AddText(font, fs, ImVec2(bx + pad, by + pad),
                    reg.complete ? IM_COL32(168, 212, 255, (int)(255.f * alpha)) : IM_COL32(246, 236, 206, (int)(255.f * alpha)), hdr);
        float cy = by + pad + lh;
        for (int i = 0; i < nlines; i++) {
            dl->AddText(font, fs * 0.9f, ImVec2(bx + pad, cy), IM_COL32(226, 230, 236, (int)(240.f * alpha)), lines[i]);
            cy += fs * 1.05f;
        }
    }
}

// The material view's legend at the right edge: the colours on the picture now, each with its material and what that does.
// Under the menu's windows, which stand on the left.
static bool matl_legend_live(void) { return vk_matlayer_debug_kinds() >= 0; }

static void matl_legend_draw(const MenuTarget *t, float scale) {
    const int kinds = vk_matlayer_debug_kinds();
    if (kinds < 0) return;
    struct Row { char name[96]; const char *look; ImU32 color; } rows[VK_MATL_KIND_HAIR];
    ImFont *font = ImGui::GetFont();
    const float size = ImGui::GetFontSize() * 0.8f, small = size * 0.8f, pad = 10 * scale, box = size * 1.3f, gap = 7 * scale;
    const char *title = menu_text(UI_MENU_MATL_LEGEND), *none = menu_text(UI_MENU_MATL_LEGEND_NONE);
    float w = font->CalcTextSizeA(size, FLT_MAX, 0, title).x;
    int n = 0;
    for (int k = 1; k <= VK_MATL_KIND_HAIR; k++) {
        const int kind = k % VK_MATL_KIND_HAIR;
        if (!(kinds >> kind & 1)) continue;
        Row &r = rows[n++];
        matl_color_name(kind, r.name, sizeof r.name);
        r.look = matl_look_text(kind);
        r.color = vk_matlayer_debug_color(kind);
        w = std::max(w, box + gap + std::max(font->CalcTextSizeA(size, FLT_MAX, 0, r.name).x,
                                             font->CalcTextSizeA(small, FLT_MAX, 0, r.look).x));
    }
    if (!n) w = std::max(w, font->CalcTextSizeA(small, FLT_MAX, 0, none).x);
    const float line = size + small, h = size + gap + (n ? n * (line + gap) - gap : small);
    const float x = t->width - w - pad - 24 * scale;
    float y = std::max(pad, (t->height - h) / 2);
    ImDrawList *dl = ImGui::GetBackgroundDrawList();
    dl->AddRectFilled(ImVec2(x - pad, y - pad), ImVec2(x + w + pad, y + h + pad), IM_COL32(0, 0, 0, 190), 6 * scale);
    dl->AddText(font, size, ImVec2(x, y), IM_COL32(255, 255, 255, 255), title);
    y += size + gap;
    if (!n) dl->AddText(font, small, ImVec2(x, y), IM_COL32(200, 200, 200, 255), none);
    for (int i = 0; i < n; i++, y += line + gap) {
        const ImVec2 a(x, y + (line - box) / 2), b(x + box, a.y + box);
        dl->AddRectFilled(a, b, rows[i].color, 3 * scale);
        dl->AddRect(a, b, IM_COL32(255, 255, 255, 120), 3 * scale, 0, scale);   // the dark colours stand out from the panel
        dl->AddText(font, size, ImVec2(b.x + gap, y), IM_COL32(255, 255, 255, 235), rows[i].name);
        dl->AddText(font, small, ImVec2(b.x + gap, y + size), IM_COL32(200, 200, 200, 235), rows[i].look);
    }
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

// The test script's own pictures: the last one of a page is saved (*shot), then the next page opens, then the searches,
// then the menu closes.
static void test_turn_page(uint64_t frame, const char **shot) {
    if (!g_test.page_ends(frame)) return;
    static std::string path;   // the present path reads it after this frame
    const char *dir = cfg_get("TOTK_MENU_TEST_DIR");
    path = std::string(dir ? dir : ".") + "/menu-test-" + std::to_string(frame) + "-" + std::to_string(g_test.page) + ".png";
    *shot = path.c_str();
    std::vector<std::string> searches;
    if (const char *q = cfg_get("TOTK_MENU_TEST_QUERY"))
        for (const char *end; *q; q = *end ? end + 1 : end) {
            end = q + strcspn(q, "|");
            searches.emplace_back(q, end);
        }
    const int next = ++g_test.page - menu_pages();   // from 0: the searches
    if (next < 0) {
        g_tab_request = g_test.page;
        if (const char *row = cfg_get("TOTK_MENU_TEST_FOCUS")) opt_focus_key(row);
    } else if (next < (int)searches.size()) {
        snprintf(g_query, sizeof g_query, "%s", searches[next].c_str());
    } else {
        g_test.page = -1;
        g_query[0] = 0;
        set_open(0);   // the next frame lays out nothing
    }
}

// Everything a picture of the menu needs before its first row: Dear ImGui, its Vulkan side, glyphs and a style that fit
// the window. After a failure the menu stays closed for good; the game goes on without it.
static bool ready_to_draw(const MenuTarget *t, float scale) {
    if (!ImGui::GetCurrentContext()) start_imgui();
    const bool new_names = amiibo_check_font_rebuild();   // the amiibo page found files whose names may need more glyphs
    if (!menu_backend_up(*t) || ((new_names || menu_fonts_stale(scale)) && !menu_fonts_build(scale))) {
        rt_log("menu: Dear ImGui Vulkan back end set-up failed; the menu stays closed");
        menu_give_up();
        return false;
    }
    int theme = menu_theme_current();
    // The custom theme draws from TOTK_MENU_COLORS, which the colour rows edit in place: rebuild the style whenever
    // the cfg changed under it (cfg_version bumps on every cfg_set), not only on a theme or scale change.
    unsigned cfg_ver = cfg_set_version();
    if (g_style_scale != scale || g_style_theme != theme ||
        (theme == MENU_THEME_CUSTOM && g_style_cfg_ver != cfg_ver)) {
        style_init(g_base_style, theme);
        ImGuiStyle sized = g_base_style;
        sized.ScaleAllSizes(scale);
        ImGui::GetStyle() = sized;
        g_style_scale = scale;
        g_style_theme = theme;
        g_style_cfg_ver = cfg_ver;
    }
    return true;
}

// What the menu costs the present path, in the log once per 600 pictures: layout and recording.
static uint64_t g_cost_ns;
struct CostOf {
    const uint64_t since = plat_now_ns();
    ~CostOf() { g_cost_ns += plat_now_ns() - since; }
};

// Reads the armor and item pouches, icons and font as soon as a save is loaded, then pre-initializes Dear ImGui /
// Vulkan and uploads the inventory GPU atlases (at most one step per gameplay frame) so the first '+' press is instant.
static void armor_screen_warm(const MenuTarget *t) {
    inv_bg_frame(t);
    if (!cfg_bool("TOTK_ARMOR_BROWSER")) return;
    bool armor_ok = armor_screen::ready(t->width, t->height);
    item_screen::warm(t->width, t->height);
    if (!armor_ok || menu_gave_up() || frame_step_world_us() < 0) return;
    const float scale = menu_scale(t->height);
    if (!ImGui::GetCurrentContext() || !menu_backend_ready() || menu_fonts_stale(scale)) {
        uint64_t t0 = plat_now_ns();
        if (!ready_to_draw(t, scale)) return;
        rt_log("menu: preloaded ImGui/Vulkan/fonts in %.1f ms", (plat_now_ns() - t0) / 1e6);
        return;
    }
    if (game_art::upload(t)) return;
    if (armor_screen::upload(t)) return;
    if (item_screen::upload(t)) return;
}

extern "C" int menu_overlay_frame(uint64_t frame, const MenuTarget *t, const char **shot) {
    *shot = nullptr;
    g_target = t;
    coords_feed_tick();   // runs with every present, whether or not anything is drawn
    update_tick();   // the toast when a background update download is ready
    cheats_frame(frame);   // cheats that write data, and those that wait for a button
    native_cheats_frame();   // the port's own switches: a setting changed outside the menu, followed
    menu_texpacks_frame();
    test_read_once();
    test_apply_sets(frame);
    if (g_perf_save.exchange(0)) cfg_save();
    perf_tick(plat_now_ns(), t);
    amiibo_tick();
    autobuild_tick();   // the Autobuild test hooks (TOTK_TEST_AUTOBUILD)
    actor_page_tick();
    outfits_tick();   // an outfit card under way
    ach_frame();
    launcher_report_frame();
    qol_apply();
    bool open = menu_is_open();
    new_settings_tick(open);
    int coop_shown = coop_menu_overlay_begin();   // ui/coop_overlay.cpp: names, messages or a panel to draw
    if (!open) {
        if (g_save_pending) g_save_pending = opt_save_tick(1) | folders_tick(true) | matl_save_tick(1);
        if (g_test.at && !g_test.opened && frame >= g_test.at) {
            g_test.opened = frame;
            g_tab_request = g_test.page = 0;
            if (const char *row = cfg_get("TOTK_MENU_TEST_FOCUS")) opt_focus_key(row);
            set_open(1);
            open = true;
        } else if (armor_screen_warm(t), !g_perf_mode && !coop_shown && !dev_console_typing() && !bench_cover_live() && !toast_live() && !ach_popup_live() && !coords_live() && !m1_durability_frames() && !armor_overlay_live() &&
                   !inv_armor_tab() && inv_items_tab() < 0 && !inv_armor_pins() && !inv_look_hint() && !mods_overlay_live() && !guides_live() && !path_overlay_live() && !flight_overlay_live() && !map_chests_live() && !map_hints_live() && !armor_effects_live() &&
                   !game_hud_live() && !matl_legend_live() && !screenshot_card()) {
            layout_edit_stop();
            return 0;
        }
    }
    if (menu_gave_up()) {
        set_open(0);
        return 0;
    }
    const CostOf layout;
    const float scale = menu_scale(t->height);
    if (!ready_to_draw(t, scale)) return 0;
    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2((float)t->width, (float)t->height);
    static uint64_t last_layout;
    const bool fresh = menu_open_changed();
    if (fresh) {   // what was held, open or running before has nothing to do with this time
        last_layout = 0;
        g_modal = false;
        io.ClearInputKeys();
        io.ClearInputMouse();
        if (!ImGui::GetCurrentContext()->OpenPopupStack.empty()) ImGui::ClosePopupToLevel(0, false);
        if (g_tab_request >= 0) g_focus_page = g_tab_request;   // opening on a given tab: its first row has the cursor
        else opt_focus_restore();   // reopening: the cursor and the scroll stay where the player left them
    }
    // A picture that took long (a loading screen) counts as a tenth of a second, so nothing held repeats many times over.
    const double passed = last_layout ? (double)(layout.since - last_layout) / 1e9 : 1.0 / 60;
    io.DeltaTime = (float)std::clamp(passed, 0.0001, 0.1);
    last_layout = layout.since;
    static bool typed;   // a chat message or a console command is typed over the game: the keyboard is its own
    bool typing = !open && (coop_chat_typing() || dev_console_typing());
    if (typing != typed) typed = typing, io.ClearInputKeys();
    if (typing) {
        menu_input_feed(io);
    } else if (!open) {   // the overlay alone: no input reaches ImGui
    } else if (g_test.page < 0) {
        menu_input_feed(io);
        menu_input_feed_pad(io, fresh);
    } else {   // the script's pages: a hand on the mouse meanwhile must not change a setting
        menu_input_drop();
        test_keys_frame(io);
        if (g_test_page >= 0) g_tab_request = g_test_page, g_test_page = -1;
    }
    ImGui_ImplVulkan_NewFrame();
    ImGui::NewFrame();
    const bool folders_wait = open && folders_tick(false);   // before the rows, which show how it goes
    if (!open) layout_edit_stop();
    if (open && layout_edit_on()) {   // the layout editor in the menu's place: the game's own menu stays in full view
        if (!layout_edit_frame(scale)) set_open(0);
    } else if (open) {
        menu_bg_frame(t);   // the background draw list: under every window
        inv_bg_frame(t);   // its row says here when a picture cannot be read
        layout_dock(t->width, t->height, scale);
    }
    path_overlay_draw(t, scale);
    flight_overlay_draw(t, scale);
    game_hud_draw(t, scale);   // behind the menu: enemy health, stamina and the like
    guides_draw(t, scale);   // under the other overlays
    matl_legend_draw(t, scale);
    coop_menu_overlay_draw(t->width, t->height, scale, shot);
    perf_draw(t, scale);
    mods_overlay_draw(t, scale);
    bench_cover_draw(t, scale);
    dev_console_draw((float)t->width, (float)t->height, scale);
    toast_draw(t, scale);
    ach_popup_draw(t, scale);
    m1_durability_draw(t, scale);
    const bool looking = inv_look_open();   // no hints of the hidden panels over Look mode's picture
    if (!open && !looking && !inv_armor_drawn() && !inv_items_drawn()) armor_effects_draw(t);
    if (!open && inv_armor_drawn()) armor_screen::draw(t, looking);
    else if (!open && inv_items_drawn()) item_screen::draw(t, looking);
    else if (!open && !looking && inv_armor_tab()) armor_grid_hint(t);
    else armor_overlay_draw(t, scale);
    if (!open && !looking && inv_armor_pins()) armor_pins_draw(t);
    if (!open && looking) look_draw(t);
    if (!open) map_chests_draw(t);
    if (!open) map_hints_draw(t);
    coords_draw(scale);
    if (screenshot_card() && screenshot_taking()) outfit_card_draw(photo_draw_list(g_card_list), (int)t->width, (int)t->height);
    ImGui::Render();
    if (g_inv_list.frame == ImGui::GetFrameCount()) ImGui::GetDrawData()->AddDrawList(g_inv_list.list);
    if (open && !layout_edit_on()) dock_hide(ImGui::GetDrawData());
    if (open) g_save_pending = opt_save_tick(0) | folders_wait | matl_save_tick(0);
    if (g_prof_shot_req) {
        g_prof_shot_req = 0;
        *shot = g_prof_shot_path;
    }
    test_turn_page(frame, shot);
    return ImGui::GetDrawData()->TotalVtxCount > 0;
}
static int g_inv_drawn_frame = -1;

extern "C" int menu_overlay_has_inventory(void) {
    return menu_backend_ready() && g_inv_list.list && g_inv_list.frame == ImGui::GetFrameCount() && g_inv_list.list->VtxBuffer.Size > 0;
}

extern "C" void menu_overlay_inventory_draw(VkCommandBuffer cb) {
    if (!menu_overlay_has_inventory()) return;
    const ImDrawData *all = ImGui::GetDrawData();
    ImDrawData d;
    d.Valid = true;
    d.DisplayPos = all->DisplayPos;
    d.DisplaySize = all->DisplaySize;
    d.FramebufferScale = all->FramebufferScale;
    d.OwnerViewport = all->OwnerViewport;
    d.AddDrawList(g_inv_list.list);
    ImGui_ImplVulkan_RenderDrawData(&d, cb);
    g_inv_drawn_frame = ImGui::GetFrameCount();
}

extern "C" int menu_overlay_photo(void) {
    const PhotoList &l = screenshot_card() ? g_card_list : g_inv_list;
    return menu_backend_ready() && l.list && l.frame == ImGui::GetFrameCount() && l.list->VtxBuffer.Size > 0;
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
    if (!screenshot_card()) g_inv_drawn_frame = ImGui::GetFrameCount();
}

extern "C" void menu_overlay_draw(VkCommandBuffer cb) {
    {
        const CostOf recording;
        ImDrawData *all = ImGui::GetDrawData();
        if (g_inv_drawn_frame == ImGui::GetFrameCount() && g_inv_list.list) {
            ImDrawData d;
            d.Valid = true;
            d.DisplayPos = all->DisplayPos;
            d.DisplaySize = all->DisplaySize;
            d.FramebufferScale = all->FramebufferScale;
            d.OwnerViewport = all->OwnerViewport;
            for (int i = 0; i < all->CmdListsCount; i++)
                if (all->CmdLists[i] != g_inv_list.list) d.AddDrawList(all->CmdLists[i]);
            if (d.CmdListsCount > 0) ImGui_ImplVulkan_RenderDrawData(&d, cb);
        } else {
            ImGui_ImplVulkan_RenderDrawData(all, cb);
        }
    }
    static int pictures;
    if (++pictures < 600) return;
    rt_log("menu: %.3f ms CPU per open frame (layout and recording, mean of 600)", (double)g_cost_ns / 1e6 / pictures);
    pictures = 0;
    g_cost_ns = 0;
}
