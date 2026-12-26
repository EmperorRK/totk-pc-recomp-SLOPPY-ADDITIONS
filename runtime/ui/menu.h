// The in-game menu as the rest of the port sees it. It is drawn with Dear ImGui over the game's picture (ui/menu.cpp), and
// it knows no window system. The window sends it events, the present path asks it for a picture, and what the menu wants
// from the window is at the end of this file.
//
// F1 opens and closes it, Esc and the "Continue" button too; on a controller Minus and Plus together open it and B closes it
// (input_menu_gate in input.h). The game keeps running behind the open menu and gets no input (input_menu), and the mouse is free.
//
// Two settings drive it without a player, for tests:
//   TOTK_MENU_TEST=<frame>[:<frames per page>]   opens it at that frame, turns through the pages and has one picture of each
//                                                saved to TOTK_MENU_TEST_DIR
//   TOTK_MENU_TEST_SET=<frame>:<key>=<value>[,<key>=<value>...][;<frame>:...]
//                                                changes settings at those frames; SAVE=1 writes totk.ini
#pragma once
#include <stdint.h>
#include <vulkan/vulkan.h>

#ifdef __cplusplus
extern "C" {
#endif

// ---- from any thread

int menu_is_open(void);
int menu_takes_text(void);   // the keyboard is the menu's: it is open, or a chat message is typed over the game (coop_chat.c)
void menu_toggle(void);

// What the port's function keys do (ui/window_keys.h)
void menu_perf_cycle(void);          // F10: the next performance overlay, from none over the frame rate to the pipeline
void menu_prof_cycle_view(void);     // Shift+F10: what the pipeline overlay lists: options, calls or both
void menu_prof_pin_baseline(void);   // Ctrl+F10: compare with the numbers of this moment, or stop comparing
void menu_prof_export_csv(void);     // Alt+F10: the overlay's numbers as a CSV file
void menu_bench_toggle(void);        // Ctrl+F11: starts the 60-second benchmark, or ends it early
void menu_problem_report(void);      // Ctrl+F8: closes the menu, then saves a problem report (problem_report.c)

// A line at the top of the picture for ms milliseconds, in place of the one before. text is a UiTextId; for the other two it
// is a format that takes the value (a double) or the name.
void menu_toast(int text, int ms);
void menu_toast_value(int text, double value, int ms);
void menu_toast_name(int text, const char *name, int ms);

// ---- from the window's thread: what the player does, in the order it happens. A closed menu lets it all go by. Positions are in
// pixels of the window's picture.

void menu_event_key(int key, int down);   // key: an ImGuiKey
void menu_event_mouse_pos(float x, float y);
void menu_event_mouse_button(int button, int down);   // 0 left, 1 right, 2 middle
void menu_event_wheel(float dx, float dy);
void menu_event_focus(int focused);
// Typed characters, no control characters: a whole code point (SDL), or UTF-16 as Windows sends it, where a character beyond
// the first 65,536 comes in two halves.
void menu_event_char(unsigned codepoint);
void menu_event_char16(unsigned unit);

// ---- from the present path (gfx_present.c), which holds its lock

// The picture the menu is drawn on: the swapchain's image, with the game already in it.
typedef struct {
    VkInstance instance;
    VkPhysicalDevice phys;
    VkDevice device;
    uint32_t queue_family;
    VkQueue queue;             // shared: vk_queue_lock around every use
    VkFormat format;
    uint32_t width, height;
    int image_w, image_h;      // the size the game drew its part at
    int scaler;                // how that came to the window's size last time: 0 it had it, 1 a bilinear blit, 2 FSR 1
} MenuTarget;

// Makes the menu's and the overlay's drawing for this picture. 0: nothing to draw. frame is the number of the picture, 0 when it
// is not known. *shot becomes a file name when a test wants the finished picture saved, else NULL. The first picture with
// something to draw also sets up Dear ImGui and its font, which takes a moment; without anything to draw it is next to free.
int menu_overlay_frame(uint64_t frame, const MenuTarget *t, const char **shot);
// Records that drawing. cb is inside dynamic rendering, with the picture as its colour attachment.
void menu_overlay_draw(VkCommandBuffer cb);
// The part of that frame a clean photo keeps, Inventory+'s own screens: whether there is one, and recording it alone.
// menu_overlay_draw still draws all of it, so what this draws is covered again on the screen.
int menu_overlay_photo(void);
void menu_overlay_photo_draw(VkCommandBuffer cb);
const MenuTarget *menu_target(void);   // the present being laid out, for pages with a texture of their own; NULL before one
void menu_vk_release(void);            // the device is about to go: gives back all the menu has on it

// Tries the check every font file goes through before Dear ImGui may read it, on a good font and on broken copies of it. 1 when
// it tells them apart (--probe-window).
int menu_font_check(void);

// ---- what the menu asks of the window (gfx_window_win.c, gfx_window_sdl.c)

void gfx_window_apply_settings(void);    // take up a changed TOTK_FULLSCREEN or TOTK_WINDOW_SIZE
void gfx_window_request_close(void);     // end the program, as the window's own close button does
void gfx_window_request_restart(void);   // the same, and start it again with the same command line
// About the monitor the window is on; 0 when it is not known.
int gfx_window_monitor_size(int *w, int *h);   // in pixels
double gfx_window_refresh_hz(void);
unsigned gfx_window_dpi(void);   // 96 is a display scale of 100 %; any thread
// The present mode in use, by its TOTK_VK_PRESENT name. The driver may not have the one that was set. "" while there is no
// swapchain; any thread.
const char *gfx_window_present_mode(void);
// The window mode asked for (TOTK_FULLSCREEN) and the one in effect: 0 windowed, 1 borderless, 2 exclusive; the second is
// -1 before the first swapchain. Any thread.
int gfx_cfg_fullscreen(void);
int gfx_window_fullscreen_mode(void);

#ifdef __cplusplus
}
#endif
