"""Check the keyboard and mouse of the game's window (runtime/input_mouse.c with input_win.c or input_sdl.c) on a made-up
Windows and a made-up SDL: no window opens and the real pointer stays where it is.

python tests/input_window_check.py --cc clang --deps <folder with SDL3's headers>
    runs the checks, then plants faults in copies of the sources and expects the checks to notice each one.
python tests/input_window_check.py --cc clang --deps <folder> --against <another runtime folder>
    instead gives both versions the same random input and compares everything the port can ask them.

SDL's half needs SDL's headers, not its library; it is left out when they are neither in runtime/deps nor in --deps. The Windows half runs on Windows.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import itertools
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / 'runtime'

# The rest of the port, as far as the back ends ask it.
PORT = r'''
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "host.h"
static int allowed = 1, menu, typing, playing = 1, cursor_key, os_refuses, art, art_size, logs, resets;
static unsigned settings = 1;
static double tweak; static int tweak_c, tweak_r, tweaks;
static float px, py;                 // where the made-up pointer is, in a window of 800 x 400
static int seen_over;                // and whether it is over the window
int input_cursor_allowed(void) { return allowed; }
int menu_is_open(void) { return menu; }
int coop_chat_typing(void) { return typing; }
int input_gameplay_active(void) { return playing; }
int input_cursor_key(void) { return cursor_key; }
unsigned cfg_version(void) { return settings; }
int cfg_bool(const char *name) { return !strcmp(name, "TOTK_POINTER_IMAGE") && art; }
void gameplay_tweaks_reset(void) { resets++; }
void gameplay_tweaks_wheel(double delta, int c, int r) { tweak = delta, tweak_c = c, tweak_r = r, tweaks++; }
void rt_log(const char *fmt, ...) { (void)fmt; logs++; }
void cursor_art(uint32_t *argb, int size, int *hot) { art_size = size, *hot = 1; memset(argb, 0x80, (size_t)size * size * 4); }
'''

WIN = r'''
#include <windows.h>
#define THE_WINDOW ((HWND)(uintptr_t)16)
static HWND front;
static short async[256];
static RECT clip; static int clipped, small;
static HCURSOR shown = (HCURSOR)(uintptr_t)1;
static RAWINPUT raw;
static UINT dpi = 96;
static HWND fake_front(void) { return front; }
static SHORT fake_async(int vk) { return async[vk & 255]; }
static BOOL fake_rect(HWND h, RECT *r) { (void)h; *r = (RECT){0, 0, 800, 400}; return 1; }
static BOOL fake_to_screen(HWND h, POINT *p) { (void)h; p->x += 100, p->y += 50; return 1; }
static BOOL fake_to_client(HWND h, POINT *p) { (void)h; p->x -= 100, p->y -= 50; return 1; }
static BOOL fake_clip(const RECT *r) { if (r && os_refuses) return 0; clipped = r != NULL; if (r) clip = *r; return 1; }
static BOOL fake_small(HWND h) { (void)h; return small; }
static BOOL fake_where(POINT *p) { p->x = (LONG)px + 100, p->y = (LONG)py + 50; return 1; }
static BOOL fake_place(int x, int y) { px = (float)(x - 100), py = (float)(y - 50); return 1; }
static HCURSOR fake_show(HCURSOR c) { shown = c; return NULL; }
static UINT fake_dpi(HWND h) { (void)h; return dpi; }
static UINT fake_raw(HRAWINPUT h, UINT what, void *out, UINT *size, UINT header) {
    (void)h, (void)what, (void)header;
    if (os_refuses) return (UINT)-1;
    memcpy(out, &raw, sizeof raw);
    return *size;
}
static BOOL fake_register(const RAWINPUTDEVICE *d, UINT n, UINT size) {
    return !os_refuses && n == 1 && size == sizeof *d && d->usUsagePage == 1 && d->usUsage == 2 && d->hwndTarget == THE_WINDOW && !d->dwFlags;
}
#define GetForegroundWindow fake_front
#define GetAsyncKeyState fake_async
#define GetClientRect fake_rect
#define ClientToScreen fake_to_screen
#define ScreenToClient fake_to_client
#define ClipCursor fake_clip
#define IsIconic fake_small
#define GetCursorPos fake_where
#define SetCursorPos fake_place
#define SetCursor fake_show
#define GetDpiForWindow fake_dpi
#define GetRawInputData fake_raw
#define RegisterRawInputDevices fake_register
#include "input_win.c"
HWND gfx_window_handle(void) { return THE_WINDOW; }

static LRESULT answer;
static int msg(UINT m, WPARAM w, LPARAM l) { answer = 77; return input_window_msg(THE_WINDOW, m, w, l, &answer); }
// Codes and places on the keyboard as Windows sends them.
static int vk_of(int key) {
    static const uint8_t others[] = {
        VK_SPACE, VK_TAB, VK_LSHIFT, VK_LCONTROL, VK_UP, VK_DOWN, VK_LEFT, VK_RIGHT, 1, 2, 4, 5, 6, VK_RETURN, VK_BACK, VK_RSHIFT,
        VK_RCONTROL, VK_LMENU, VK_CAPITAL, VK_INSERT, VK_DELETE, VK_HOME, VK_END, VK_PRIOR, VK_NEXT, VK_F2, VK_F3, VK_F4, VK_F5,
        VK_F6, VK_F7, VK_F9, VK_F12, 0x60, 0x61, 0x62, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, VK_ADD, VK_SUBTRACT, VK_MULTIPLY,
        VK_DIVIDE, VK_DECIMAL, VK_OEM_MINUS, VK_OEM_PLUS, VK_OEM_4, VK_OEM_6, VK_OEM_1, VK_OEM_7, VK_OEM_COMMA, VK_OEM_PERIOD,
        VK_OEM_2, VK_OEM_5, VK_OEM_3};
    return key < KEY_0 ? 'A' + key - KEY_A : key < KEY_SPACE ? '0' + key - KEY_0 : others[key - KEY_SPACE];
}
static int key_message(int vk, int down, int repeat) {
    int code = vk, place = 0x10, right = 0;
    if (vk == VK_LSHIFT) code = VK_SHIFT, place = 0x2a;
    if (vk == VK_RSHIFT) code = VK_SHIFT, place = 0x36;
    if (vk == VK_LCONTROL || vk == VK_RCONTROL) code = VK_CONTROL, place = 0x1d, right = vk == VK_RCONTROL;
    if (vk == VK_LMENU) code = VK_MENU, place = 0x38;
    async[vk] = down ? (short)0x8000 : 0;
    return msg(down ? code == VK_MENU ? WM_SYSKEYDOWN : WM_KEYDOWN : code == VK_MENU ? WM_SYSKEYUP : WM_KEYUP, (WPARAM)code,
               1 | place << 16 | right << 24 | repeat << 30);
}
static void start(void) { msg(WM_CREATE, 0, 0); }
static void focus(int on) {
    front = on ? THE_WINDOW : NULL;
    if (!on) memset(async, 0, sizeof async);
    msg(WM_ACTIVATEAPP, (WPARAM)on, 0), msg(on ? WM_SETFOCUS : WM_KILLFOCUS, 0, 0);
}
static int press(int key, int down, int repeat) { return key_message(vk_of(key), down, repeat); }
static void escape(int down, int repeat) { key_message(VK_ESCAPE, down, repeat); }
static void f8(int down) { key_message(VK_F8, down, 0); }
static void button(int key, int down) {
    int i = key - KEY_MOUSE_L;
    async[vk_of(key)] = down ? (short)0x8000 : 0;
    static const UINT downs[] = {WM_LBUTTONDOWN, WM_RBUTTONDOWN, WM_MBUTTONDOWN, WM_XBUTTONDOWN, WM_XBUTTONDOWN};
    if (down) msg(downs[i], (WPARAM)(i == 3 ? XBUTTON1 : i == 4 ? XBUTTON2 : 0) << 16, 0);
}
static void feed_raw(double dx, double dy, int turned) {
    raw = (RAWINPUT){.header.dwType = RIM_TYPEMOUSE};
    raw.data.mouse.lLastX = (LONG)dx, raw.data.mouse.lLastY = (LONG)dy;
    if (turned) raw.data.mouse.usButtonFlags = RI_MOUSE_WHEEL, raw.data.mouse.usButtonData = (USHORT)(SHORT)turned;
    msg(WM_INPUT, 0, 0);
}
static void move(double dx, double dy) { feed_raw(dx, dy, 0); }
static void turn(int turned) { feed_raw(0, 0, turned); if (front) msg(WM_MOUSEWHEEL, (WPARAM)(unsigned)(turned << 16), 0); }
static void point(float x, float y) { px = x, py = y; seen_over = x >= 0 && y >= 0 && x < 800 && y < 400; }
static void minimize(int on) { small = on; msg(WM_SIZE, 0, 0); }
static void settle(void) {}
static int os_holds(void) { return clipped && clip.left == 100 && clip.top == 50 && clip.right == 900 && clip.bottom == 450; }
static int own_pointer(void) { shown = (HCURSOR)(uintptr_t)1; msg(WM_SETCURSOR, 0, HTCLIENT); return shown == (HCURSOR)(uintptr_t)1 ? 0 : shown ? 1 : 2; }
#define STEP 1
'''

SDL = r'''
#include <SDL3/SDL.h>
#define THE_WINDOW ((SDL_Window *)(uintptr_t)16)
static int relative, pushed, small, focused_now, sdl_art, arrow, made;
static float scale = 1;
static SDL_Surface surface;
static SDL_WindowFlags fake_flags(SDL_Window *w) { (void)w; return (small ? SDL_WINDOW_MINIMIZED : 0) | (focused_now ? SDL_WINDOW_INPUT_FOCUS : 0); }
static bool fake_relative(SDL_Window *w, bool on) { (void)w; if (os_refuses) return false; relative = on; return true; }
static bool fake_size(SDL_Window *w, int *x, int *y) { (void)w; *x = 800, *y = 400; return true; }
static void fake_warp(SDL_Window *w, float x, float y) { (void)w; px = x, py = y; }
static bool fake_push(SDL_Event *e) { pushed += e->type == 0x9000; return true; }
static SDL_MouseButtonFlags fake_state(float *x, float *y) { *x = px, *y = py; return 0; }
static SDL_Surface *fake_surface(int w, int h, SDL_PixelFormat f) {
    if (os_refuses) return NULL;
    (void)f; surface.pitch = 4 * w; surface.pixels = malloc((size_t)w * h * 4); return &surface;
}
static void fake_drop(SDL_Surface *s) { if (s) free(s->pixels); }
static SDL_Cursor *fake_cursor(SDL_Surface *s, int x, int y) { (void)s; made++; return x == 1 && y == 1 ? (SDL_Cursor *)(uintptr_t)2 : NULL; }
static bool fake_show(SDL_Cursor *c) { sdl_art = c == (SDL_Cursor *)(uintptr_t)2; return true; }
static SDL_Cursor *fake_arrow(void) { arrow++; return (SDL_Cursor *)(uintptr_t)1; }
static float fake_scale(SDL_Window *w) { (void)w; return scale; }
static SDL_Keycode fake_char(SDL_Scancode c, SDL_Keymod m, bool e) { (void)m, (void)e; return c == SDL_SCANCODE_GRAVE ? SDLK_SCANCODE_MASK | 5 : 1000 + (unsigned)c; }
#define SDL_GetWindowFlags fake_flags
#define SDL_SetWindowRelativeMouseMode fake_relative
#define SDL_GetWindowSize fake_size
#define SDL_WarpMouseInWindow fake_warp
#define SDL_PushEvent fake_push
#define SDL_RegisterEvents(n) 0x9000
#define SDL_GetMouseState fake_state
#define SDL_CreateSurface fake_surface
#define SDL_DestroySurface fake_drop
#define SDL_CreateColorCursor fake_cursor
#define SDL_SetCursor fake_show
#define SDL_GetDefaultCursor fake_arrow
#define SDL_GetWindowDisplayScale fake_scale
#define SDL_GetKeyFromScancode fake_char
#define SDL_GetError() "made up"
#include "input_sdl.c"

static void send(SDL_Event e) { input_sdl_event(&e); }
static void settle(void) { if (pushed) pushed = 0, send((SDL_Event){.type = 0x9000}); }
static int sc_of(int key) {
    static const uint8_t others[] = {44, 43, 225, 224, 82, 81, 80, 79, 0, 0, 0, 0, 0, 40, 42, 229, 228, 226, 57, 73, 76, 74, 77, 75, 78,
        59, 60, 61, 62, 63, 64, 66, 69, 98, 89, 90, 91, 92, 93, 94, 95, 96, 97, 87, 86, 85, 84, 99, 45, 46, 47, 48, 51, 52, 54, 55, 56, 49, 53};
    return key < KEY_0 ? 4 + key - KEY_A : key == KEY_0 ? 39 : key < KEY_SPACE ? 29 + key - KEY_0 : others[key - KEY_SPACE];
}
static void scan(int code, int down, int repeat) {
    send((SDL_Event){.key = {.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP, .scancode = (SDL_Scancode)code, .down = down, .repeat = repeat}});
}
static void start(void) { input_sdl_window(THE_WINDOW); }
static void focus(int on) { focused_now = on; send((SDL_Event){.type = on ? SDL_EVENT_WINDOW_FOCUS_GAINED : SDL_EVENT_WINDOW_FOCUS_LOST}); }
static int press(int key, int down, int repeat) { scan(sc_of(key), down, repeat); return 0; }
static void escape(int down, int repeat) { scan(41, down, repeat); }
static void f8(int down) { scan(65, down, 0); }
static void button(int key, int down) {
    static const uint8_t buttons[] = {1, 3, 2, 4, 5};
    send((SDL_Event){.button = {.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP, .button = buttons[key - KEY_MOUSE_L],
                                .down = down, .x = px, .y = py}});
}
static void move(double dx, double dy) {
    send((SDL_Event){.motion = {.type = SDL_EVENT_MOUSE_MOTION, .xrel = (float)dx, .yrel = (float)dy, .x = relative ? -5 : px, .y = relative ? -5 : py}});
}
static void turn(int turned) {
    static int flip;
    flip = !flip;
    send((SDL_Event){.wheel = {.type = SDL_EVENT_MOUSE_WHEEL, .y = (float)(flip ? -turned : turned) / 120,
                               .direction = flip ? SDL_MOUSEWHEEL_FLIPPED : SDL_MOUSEWHEEL_NORMAL}});
}
static void point(float x, float y) {
    int over = x >= 0 && y >= 0 && x < 800 && y < 400;
    px = x, py = y;
    if (over != seen_over) send((SDL_Event){.type = over ? SDL_EVENT_WINDOW_MOUSE_ENTER : SDL_EVENT_WINDOW_MOUSE_LEAVE});
    else if (over) move(0, 0);
    seen_over = over;
}
static void minimize(int on) { small = on; send((SDL_Event){.type = SDL_EVENT_WINDOW_MINIMIZED}); }
static int os_holds(void) { return relative; }
static int own_pointer(void) { input_sdl_idle(); return relative ? 2 : sdl_art; }
#define STEP 0.25
'''

CHECKS = r'''
static int failed;
#define CHECK(x) do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); failed = 1; } } while (0)
#define HELD(yes) (settle(), ikb_captured() == (yes) && os_holds() == (yes))
static void ask(void) { ikb_cursor_update(); settle(); }
static int tap(int key) { int r = press(key, 1, 0); press(key, 0, 0); return r; }
int main(void) {
    int32_t dx, dy;
    float x, y;
    start();
    CHECK(HELD(0) && ikb_capture_generation() == 0 && !ikb_foreground());

    // the focus takes hold and lets go; each time counts; a refusal does not
    focus(1); CHECK(HELD(1) && ikb_capture_generation() == 1 && ikb_foreground());
    ask(); CHECK(HELD(1) && ikb_capture_generation() == 1);
    resets = 0; focus(0); CHECK(HELD(0) && ikb_capture_generation() == 1 && resets);
    os_refuses = 1, focus(1); CHECK(HELD(0) && ikb_capture_generation() == 1);
    os_refuses = 0, ask(); CHECK(HELD(1) && ikb_capture_generation() == 2);
    allowed = 0, ask(); CHECK(HELD(0));
    allowed = 1, ask(); CHECK(HELD(1) && ikb_capture_generation() == 3);
    input_cursor_suspend(1); CHECK(HELD(0));
    input_cursor_suspend(0); CHECK(HELD(1));
    minimize(1); CHECK(HELD(0));
    minimize(0); CHECK(HELD(1));

    // Escape, and the menu it opens
    escape(1, 0); CHECK(HELD(0) && input_cursor_released() && ikb_escape());
    ikb_menu_closed(), ask(); CHECK(HELD(1) && !input_cursor_released());
    escape(1, 1); CHECK(HELD(1));                      // still down from before
    escape(0, 0); CHECK(!ikb_escape());
    typing = 1, escape(1, 0), escape(0, 0), typing = 0; CHECK(HELD(1));

    // the cursor key: every key there is, and the mouse's buttons
    for (int k = KEY_NONE + 1; k < KEY_COUNT; k++) {
        int mouse = k >= KEY_MOUSE_L && k <= KEY_MOUSE_X2;
        cursor_key = k;
        if (mouse) button(k, 1); else press(k, 1, 0);
        if (!HELD(0) || !ikb_down(k)) printf("key %d\n", k), failed = 1;
        for (int other = KEY_NONE; other <= KEY_COUNT; other++) if (ikb_down(other) != (other == k)) printf("key %d is also %d\n", k, other), failed = 1;
        if (!mouse) { press(k, 1, 1); CHECK(HELD(0)); }   // held on
        if (mouse) button(k, 0); else press(k, 0, 0);
        CHECK(!ikb_down(k));
        ikb_menu_closed(), ask(); CHECK(HELD(0));      // let go on purpose: a menu that closes changes nothing
        if (mouse) button(k, 1), button(k, 0); else tap(k);
        CHECK(HELD(1));
    }
    cursor_key = KEY_C, menu = 1, tap(KEY_C); CHECK(HELD(1));
    menu = 0, tap(KEY_D); CHECK(HELD(1));
    tap(KEY_C); escape(1, 0), escape(0, 0), ikb_menu_closed(), ask(); CHECK(HELD(0));   // Escape came second
    button(KEY_MOUSE_L, 1); CHECK(HELD(1)); button(KEY_MOUSE_L, 0);
    tap(KEY_C); focus(0), focus(1); CHECK(HELD(1));    // coming back holds
    cursor_key = 0;
#ifdef _WIN32
#ifndef CHECK_SDL
    cursor_key = KEY_LCTRL; CHECK(press(KEY_LCTRL, 1, 0) == 1 && answer == 0); press(KEY_LCTRL, 0, 0);
    CHECK(press(KEY_RCTRL, 1, 0) == 0 && HELD(0)); press(KEY_RCTRL, 0, 0); tap(KEY_LCTRL); CHECK(HELD(1));
    cursor_key = 0;
    msg(WM_MOUSEACTIVATE, 0, HTCAPTION), msg(WM_SIZE, 0, 0); CHECK(HELD(0));
    msg(WM_MOUSEACTIVATE, 0, HTCLIENT); CHECK(HELD(0));
    msg(WM_LBUTTONDOWN, 0, 0); CHECK(HELD(1));
    msg(WM_ENTERSIZEMOVE, 0, 0); CHECK(HELD(0)); msg(WM_EXITSIZEMOVE, 0, 0); CHECK(HELD(1));
    clipped = 0, msg(WM_MOVE, 0, 0); CHECK(HELD(1) && ikb_captured());                  // Windows forgot the limits
    msg(WM_CLOSE, 0, 0); CHECK(HELD(0)); msg(WM_ACTIVATEAPP, 1, 0); CHECK(HELD(1));
    CHECK(msg(WM_SYSCOMMAND, SC_KEYMENU | 3, 0) == 1 && answer == 0 && !msg(WM_SYSCOMMAND, SC_KEYMENU, 'x') && !msg(WM_SYSCOMMAND, SC_CLOSE, 0));
    shown = (HCURSOR)(uintptr_t)1; CHECK(!msg(WM_SETCURSOR, 0, HTCAPTION) && msg(WM_SETCURSOR, 0, HTCLIENT) && answer == TRUE && !shown);
    raw = (RAWINPUT){.header.dwType = RIM_TYPEMOUSE, .data.mouse = {.usFlags = MOUSE_MOVE_ABSOLUTE, .lLastX = 500}};
    ikb_mouse_take(&dx, &dy), msg(WM_INPUT, 0, 0), ikb_mouse_take(&dx, &dy); CHECK(!dx);
    raw = (RAWINPUT){.header.dwType = RIM_TYPEKEYBOARD, .data.mouse.lLastX = 500}, msg(WM_INPUT, 0, 0), ikb_mouse_take(&dx, &dy); CHECK(!dx);
    os_refuses = 1, move(9, 9), os_refuses = 0, ikb_mouse_take(&dx, &dy); CHECK(!dx);
    logs = 0, msg(WM_CREATE, 0, 0); CHECK(!logs); os_refuses = 1, msg(WM_CREATE, 0, 0), os_refuses = 0; CHECK(logs == 1);
    CHECK(input_key_char(KEY_A) == 0 && input_key_char(KEY_F12) == 0 && input_key_char(KEY_COMMA) == (MapVirtualKeyW(VK_OEM_COMMA, MAPVK_VK_TO_CHAR) & 0x7fffffff));
#endif
#endif
#ifdef CHECK_SDL
    CHECK(input_key_char(KEY_A) == 0 && input_key_char(KEY_COMMA) == 1054 && input_key_char(KEY_MINUS) == 1045 && input_key_char(KEY_GRAVE) == 0);
    press(KEY_W, 1, 0), escape(1, 0), f8(1), focus(0);
    focus(1); CHECK(!ikb_down(KEY_W) && !ikb_escape() && !input_flight_key() && HELD(1));   // let go elsewhere
    for (int i = 0; i < 3; i++) turn(40);
    CHECK(ikb_wheel_take() == 1);
    allowed = 0, ask(), point(200, 100), allowed = 1, ask(), move(3, 3);
    CHECK(ikb_pointer(&x, &y) && fabs(x - 0.25) < 1e-6);   // while held, the events have no place
#endif
    f8(1); CHECK(input_flight_key()); f8(0); CHECK(!input_flight_key());

    // movement: parts add up, taking hold starts anew, the way moved counts always
    ikb_mouse_take(&dx, &dy);
    uint32_t way = ikb_mouse_travel();
    for (int i = 0; i < 8; i++) move(3 * STEP, -5 * STEP);
    ikb_mouse_take(&dx, &dy);
    CHECK(dx == 24 * STEP && dy == -40 * STEP && ikb_mouse_travel() - way == 64 * STEP);
    ikb_mouse_take(&dx, &dy); CHECK(!dx && !dy);
    move(7, 7), focus(0), way = ikb_mouse_travel(), move(4, -4), focus(1), ikb_mouse_take(&dx, &dy);
    CHECK(!dx && !dy && ikb_mouse_travel() - way == 8);

    // the wheel: whole notches, the rest kept, both ways; the tweaks get it the other way round
    while (ikb_wheel_take()) {}
    tweaks = 0, turn(120); CHECK(ikb_wheel_take() == 1 && tweaks == 1 && tweak == -1 && !tweak_c && !tweak_r);
    turn(180); CHECK(ikb_wheel_take() == 1); turn(30); CHECK(ikb_wheel_take() == 0); turn(30); CHECK(ikb_wheel_take() == 1);
    press(KEY_C, 1, 0), turn(-240); CHECK(ikb_wheel_take() == -2 && tweak == 2 && tweak_c && !tweak_r); press(KEY_C, 0, 0);
    button(KEY_MOUSE_R, 1), playing = 0, tweaks = 0, turn(120); CHECK(!tweaks); playing = 1, turn(-120); CHECK(tweak_r); button(KEY_MOUSE_R, 0);
    ikb_wheel_take();
    allowed = 0, ask(), point(400, 100), turn(120); CHECK(ikb_wheel_take() == 1);        // over the picture
    point(-3, 100), turn(120); CHECK(ikb_wheel_take() == 0);                             // beside it

    // the pointer
    CHECK(!ikb_pointer(&x, &y));
    point(200, 100); CHECK(ikb_pointer(&x, &y) && fabs(x - 0.25) < 1e-6 && fabs(y - 0.25) < 1e-6);
    ikb_pointer_set(0.5f, 0.75f), settle(); CHECK(px == 400 && py == 300 && ikb_pointer(&x, &y) && fabs(x - 0.5) < 1e-6 && fabs(y - 0.75) < 1e-6);
    focus(0); CHECK(!ikb_pointer(&x, &y)); ikb_pointer_set(0.1f, 0.1f), settle(); CHECK(px == 400); focus(1);

    // its picture
    CHECK(own_pointer() == 0);
    art = 1, settings++; CHECK(own_pointer() == 1 && art_size == 32);
    art = 0, settings++; CHECK(own_pointer() == 0);
    allowed = 1, ask(); CHECK(own_pointer() == 2);
    return failed;
}
'''

# What a player could do, at random; after each step everything the port can ask.
TRACE = r'''
static unsigned seed;
static int any(int n) { seed = seed * 1103515245u + 12345u; return (int)(seed >> 16 & 0x7fff) % n; }
int main(int argc, char **argv) {
    int esc = 0, held[KEY_COUNT] = {0};
    (void)argc;
    seed = (unsigned)atoi(argv[1]);
    start();
    for (int i = 0; i < 150000; i++) {
        int what = any(24), key = 1 + any(KEY_COUNT - 1), mouse = key >= KEY_MOUSE_L && key <= KEY_MOUSE_X2, result = 0;
        int side = key == KEY_LSHIFT || key == KEY_RSHIFT || key == KEY_LCTRL || key == KEY_RCTRL || key == KEY_LALT;
        switch (what) {
        case 0: { int on = any(4) != 0; if (on != ikb_foreground()) { focus(on); if (!on) memset(held, 0, sizeof held), esc = 0; } break; }
        case 1: esc = !esc, escape(esc, 0); break;
        case 2: menu = any(2); if (!menu) ikb_menu_closed(); ikb_cursor_update(); break;
        case 3: allowed = any(4) != 0, ikb_cursor_update(); break;
        case 4: if (!any(4)) os_refuses = !os_refuses; break;
        case 5: input_cursor_suspend(any(3) == 0); break;
        case 6: if (!side) cursor_key = any(3) ? key : 0; break;    // the sides: see the checks
        case 7: typing = any(4) == 0; break;
        case 8: playing = any(3) != 0; break;
        case 9: point((float)(any(1000) - 100), (float)(any(500) - 50)); break;
        case 10: ikb_pointer_set((float)any(101) / 100, (float)any(101) / 100); break;
        case 11: minimize(any(3) == 0); break;
        case 12: f8(any(2)); break;
        case 13: art = any(2), settings++; break;
        case 14: turn(any(2) ? 120 * (any(5) - 2) : 30 * (any(9) - 4)); break;
        case 15: case 16: case 17: case 18: move((any(400) - 200) * STEP, (any(400) - 200) * STEP); break;
        default:
            if (what > 21 && cursor_key) key = cursor_key, mouse = key >= KEY_MOUSE_L && key <= KEY_MOUSE_X2;
            held[key] = !held[key];
            if (mouse) button(key, held[key]); else result = press(key, held[key], 0);
        }
        settle();
        int32_t dx, dy, wheel = ikb_wheel_take();
        float x = 0, y = 0;
        ikb_mouse_take(&dx, &dy);
        if (!ikb_captured()) dx = dy = 0;   // input.c throws the rest away then
        int over = ikb_pointer(&x, &y);
        unsigned keys = 0;
        for (int k = 0; k < KEY_COUNT; k++) keys = keys * 31 + (unsigned)ikb_down(k);
        if (!over) x = y = 0;
        printf("%d %d: %d %d %u %d | %d %d %u %d | %d %.3g %.3g %.1f %.1f | %x %d %d %d | %d %g %d %d %d\n", i, what, ikb_captured(), os_holds(),
               ikb_capture_generation(), input_cursor_released(), dx, dy, ikb_mouse_travel(), wheel, over, x, y, px, py, keys, ikb_escape(),
               input_flight_key(), ikb_foreground(), tweaks, tweak, tweak_c, tweak_r, result);
    }
    for (int k = 0; k < KEY_COUNT; k++) printf("%d %u\n", k, input_key_char(k));
    return 0;
}
'''

FAULTS = [   # file (/ the only system that shows it), what is broken, the text, its replacement
    ('mouse', 'Escape is a choice', 'plat_cas32(&wish, FREE_FOR_MENU, HOLD)', 'plat_xchg32(&wish, FREE_BY_CHOICE)'),
    ('mouse', 'a second Escape gives a chosen freedom to the menu', 'plat_cas32(&wish, FREE_FOR_MENU, HOLD)', 'plat_xchg32(&wish, FREE_FOR_MENU)'),
    ('mouse', 'the cursor key only lets go', 'wish == HOLD ? FREE_BY_CHOICE : HOLD', 'FREE_BY_CHOICE'),
    ('mouse', 'any menu that closes takes hold', 'plat_cas32(&wish, HOLD, FREE_FOR_MENU)', 'plat_xchg32(&wish, HOLD)'),
    ('mouse', 'old movement stays', 'plat_xchg32(&moved_x, 0);\n        plat', 'plat'),
    ('mouse', 'every look counts as taking hold', 'if (now && !held)', 'if (now)'),
    ('mouse', 'the tweaks go on', 'if (!now) gameplay_tweaks_reset();', ''),
    ('mouse/sdl', 'parts of a count are lost', '*part -= whole;', '*part = 0;'),
    ('mouse/sdl', 'a hair is missing', 'trunc(*part + copysign(1e-3, *part))', 'trunc(*part)'),
    ('mouse', 'the way moved counts only when held', 'count_up(&travel, &part_travel, fabs(dx) + fabs(dy));\n    if (!held) return;',
     'if (!held) return;\n    count_up(&travel, &part_travel, fabs(dx) + fabs(dy));'),
    ('mouse', 'the way moved goes back', 'fabs(dx) + fabs(dy)', 'dx + dy'),
    ('mouse', 'the started notch is lost', 'plat_add32(&wheel, -notches * 120)', 'plat_xchg32(&wheel, 0)'),
    ('win', 'a repeated Escape counts', 'if (l & 1 << 30) break;', 'if (l & 1 << 30 && w != VK_ESCAPE) break;'),
    ('win', 'the sides look alike', 'if (w != VK_SHIFT && w != VK_CONTROL && w != VK_MENU) return', 'return'),
    ('win', 'right is left', '(l & 1 << 24 ? 0xe000 : 0)', '0'),
    ('win', 'Alt is not heard', 'case WM_KEYDOWN: case WM_SYSKEYDOWN:', 'case WM_KEYDOWN:'),
    ('win', 'a refusal counts as held', '&& ClipCursor(&area);', '; ClipCursor(&area);'),
    ('win', 'the limits are in the window', 'OffsetRect(&area, corner.x, corner.y)', 'OffsetRect(&area, 0, 0)'),
    ('win', 'the limits stay', 'if (!hold && ikb_captured()) ClipCursor(NULL);', ''),
    ('win', 'a small window holds', '!IsIconic(window) && ', ''),
    ('win', 'a click on the frame takes hold', 'if (LOWORD(l) != HTCLIENT) mouse_wish_outside();', ''),
    ('win', 'coming back stays free', 'if (!w) mouse_wish_inside();', ''),
    ('win', 'a tablet moves the camera', '!(mouse->usFlags & MOUSE_MOVE_ABSOLUTE)', '1'),
    ('win', 'a keyboard moves the camera', '|| in.header.dwType != RIM_TYPEMOUSE', ''),
    ('win', 'the wheel has no sign', '(SHORT)mouse->usButtonData', 'mouse->usButtonData'),
    ('win', 'the wheel counts beside the picture', '(ikb_captured() || ikb_pointer(&x, &y))', '1'),
    ('win', 'Alt opens the menu of the window', '== SC_KEYMENU && l == 0', '== SC_KEYMENU && l == 1'),
    ('win', 'the arrow shows while held', 'if (!pointer && !ikb_captured()) break;', 'if (!pointer) break;'),
    ('win', 'an accent key has a mark', '& 0x7fffffff;   // without', '| 0x80000000;   // without'),
    ('win', 'a key missing', '[KEY_NUM_DIV] = VK_DIVIDE,', ''),
    ('sdl', 'a repeated Escape counts', 'if (first && !coop_chat_typing())', 'if (e->down && !coop_chat_typing())'),
    ('sdl', 'typing lets go', 'first && !coop_chat_typing()', 'first'),
    ('sdl', 'keys stay down', 'memset((void *)down, 0, sizeof down);', ''),
    ('sdl', 'Escape stays down', 'plat_xchg32(&escape_down, 0);', ''),
    ('sdl', 'coming back stays free', 'mouse_wish_inside();   // for the way back', ''),
    ('sdl', 'a refusal counts as held', 'mouse_is_held(hold);', 'mouse_is_held(hold); else if (hold) mouse_is_held(1);'),
    ('sdl', 'a small window holds', ' &&\n               !(SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED)', ''),
    ('sdl', 'a flipped wheel is not', '? -e->y : e->y', '? e->y : e->y'),
    ('sdl', 'the pointer is where it was held', 'if (!ikb_captured()) pointer_seen(e->motion.x', 'pointer_seen(e->motion.x'),
    ('sdl', 'nobody wakes the window', 'e = {.type = wake}', 'e = {.type = 0}'),
    ('sdl', 'the pointer is not placed', 'SDL_WarpMouseInWindow(window, x, y);', ''),
    ('sdl', 'the pointer never leaves', 'case SDL_EVENT_WINDOW_MOUSE_LEAVE:\n        pointer_gone();', 'case SDL_EVENT_WINDOW_MOUSE_LEAVE:'),
    ('sdl', 'the picture is chosen once', 'seen == cfg_version() + 1', 'seen'),
    ('sdl', 'a key without a character has one', 'code & SDLK_SCANCODE_MASK ? 0 : code', 'code'),
    ('sdl', 'a key missing', '[KEY_NUM_DIV] = SDL_SCANCODE_KP_DIVIDE,', ''),
]


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--cc', default=os.environ.get('CC', 'clang'))
    parser.add_argument('--deps', type=Path, help='folder with SDL3/SDL.h')
    parser.add_argument('--against', type=Path)
    args = parser.parse_args()
    usual = ROOT / 'runtime' / 'deps' / 'include'   # where building the port puts them
    if not args.deps and (usual / 'SDL3').is_dir():
        args.deps = usual
    systems = (['win'] if os.name == 'nt' else []) + (['sdl'] if args.deps else [])
    if not systems:
        raise SystemExit('nothing to check: --deps with the SDL headers is missing')
    with tempfile.TemporaryDirectory(prefix='totk-window-') as temp:
        folder, number = Path(temp), itertools.count()
        # ui/menu.h names a few of Vulkan's types; made-up ones do where its headers are not installed.
        (folder / 'vulkan').mkdir()
        (folder / 'vulkan' / 'vulkan.h').write_text('#pragma once\ntypedef void *VkInstance, *VkPhysicalDevice, *VkDevice, *VkQueue, *VkCommandBuffer;\n'
                                                    'typedef int VkFormat;\n', encoding='utf-8')

        def build(system, body, runtime=RUNTIME, sources=None):
            """The made-up system, a back end and a program; sources: where to find a changed file."""
            name = f'{system}{next(number)}'
            main, exe = folder / f'{name}.c', folder / f'{name}.exe'
            text = PORT + ('#define CHECK_SDL\n' + SDL if system == 'sdl' else WIN) + body
            for file, path in (sources or {}).items():
                text = text.replace(f'#include "input_{file}.c"', f'#include "{path.as_posix()}"')
            shared = (sources or {}).get('mouse', runtime / 'input_mouse.c')
            main.write_text(text, encoding='utf-8')
            done = subprocess.run([args.cc, '-std=gnu11', '-O1', '-march=x86-64-v3', '-Wall', '-Wextra', '-Wno-unused-function', '-Wno-unused-variable',
                                   '-Wno-unused-parameter', '-Wno-missing-field-initializers', '-Wno-unused-but-set-variable', '-D_GNU_SOURCE',
                                   '-D_CRT_SECURE_NO_WARNINGS', '-D_USE_MATH_DEFINES', '-DWIN32_LEAN_AND_MEAN', '-D_WIN32_WINNT=0x0A00',
                                   '-I', str(runtime), *(['-I', str(args.deps), '-I', str(args.deps / 'vma')] if args.deps else ['-I', str(folder)]), str(main),
                                   *([str(shared)] if shared.exists() else []), '-o', str(exe),
                                   *(['-luser32', '-lgdi32'] if os.name == 'nt' else ['-lm', '-lpthread'])], capture_output=True, text=True)
            if done.returncode:
                raise SystemExit(f'{name} does not compile:\n{done.stderr[:3000]}')
            return exe

        for system in systems:
            subprocess.run([str(build(system, CHECKS))], check=True, timeout=60)

        def noticed(fault):
            index, (which, what, good, bad) = fault
            which, _, only = which.partition('/')
            text = (RUNTIME / f'input_{which}.c').read_text(encoding='utf-8')
            if text.count(good) != 1:
                return f'fault "{what}": its text is in the source {text.count(good)} times'
            broken = folder / f'broken{index}.c'
            broken.write_text(text.replace(good, bad), encoding='utf-8')
            tried = [only] if only else systems if which == 'mouse' else [which]
            if any(subprocess.run([str(build(s, CHECKS, sources={which: broken}))], capture_output=True, timeout=60).returncode for s in tried):
                return None
            return f'fault not noticed: {which}, {what}'

        faults = [f for f in enumerate(FAULTS) if f[1][0] == 'mouse' or f[1][0].split('/')[-1] in systems]
        if not args.against:
            with ThreadPoolExecutor(6) as pool:
                missed = [m for m in pool.map(noticed, faults) if m]
            if missed:
                raise SystemExit('\n'.join(missed))
            print(f'window input ({", ".join(systems)}): checks passed, {len(faults)} planted faults noticed')
        for system in systems if args.against else []:
            old, new = build(system, TRACE, args.against), build(system, TRACE)
            with ThreadPoolExecutor(6) as pool:
                outs = list(pool.map(lambda job: subprocess.run([str(job[0]), str(job[1])], check=True, capture_output=True, text=True, timeout=300).stdout.splitlines(),
                                     [(exe, seed) for seed in (1, 2, 3) for exe in (old, new)]))
            for i in range(0, len(outs), 2):
                differ = [(a, b) for a, b in zip(outs[i], outs[i + 1]) if a != b]
                print(f'  {system}: {len(outs[i])} steps, {len(differ)} differ')
                for a, b in differ[:3]:
                    print(f'    old {a}\n    new {b}')
            print(f'  the checks on the old {system}:')
            print('   ', subprocess.run([str(build(system, CHECKS, args.against))], capture_output=True, text=True, timeout=60).stdout.replace('\n', '\n    ')[:600])


if __name__ == '__main__':
    main()
