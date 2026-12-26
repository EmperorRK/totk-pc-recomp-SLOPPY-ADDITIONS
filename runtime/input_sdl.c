// Keyboard and mouse of SDL's window (input_wsys.h), for Linux. SDL tells of every change by an event on the window's
// thread and only answers questions there, so this keeps what is held and where the pointer is for the other threads.
#include <string.h>

#include <SDL3/SDL.h>

#include "cfg.h"
#include "coop_chat.h"
#include "gameplay_tweaks.h"
#include "host.h"
#include "input.h"
#include "input_map.h"
#include "input_sdl.h"
#include "input_wsys.h"
#include "platform/platform.h"
#include "ui/menu.h"

static SDL_Window *window;
static volatile int32_t in_front, pushed_aside;   // the window has the focus; it is being switched to full screen or back
static volatile uint8_t down[KEY_COUNT];
static volatile int32_t escape_down, f8_down;

// ---- keys ----

// SDL's scancodes number the letters and the digits 1 to 9, 0 in a row, on both parts of the keyboard.
static const SDL_Scancode codes[KEY_COUNT] = {
    [KEY_0] = SDL_SCANCODE_0, [KEY_NUM0] = SDL_SCANCODE_KP_0,
    [KEY_SPACE] = SDL_SCANCODE_SPACE, [KEY_TAB] = SDL_SCANCODE_TAB, [KEY_ENTER] = SDL_SCANCODE_RETURN,
    [KEY_BACKSPACE] = SDL_SCANCODE_BACKSPACE, [KEY_LSHIFT] = SDL_SCANCODE_LSHIFT, [KEY_RSHIFT] = SDL_SCANCODE_RSHIFT,
    [KEY_LCTRL] = SDL_SCANCODE_LCTRL, [KEY_RCTRL] = SDL_SCANCODE_RCTRL, [KEY_LALT] = SDL_SCANCODE_LALT,
    [KEY_CAPSLOCK] = SDL_SCANCODE_CAPSLOCK, [KEY_UP] = SDL_SCANCODE_UP, [KEY_DOWN] = SDL_SCANCODE_DOWN,
    [KEY_LEFT] = SDL_SCANCODE_LEFT, [KEY_RIGHT] = SDL_SCANCODE_RIGHT, [KEY_INSERT] = SDL_SCANCODE_INSERT,
    [KEY_DELETE] = SDL_SCANCODE_DELETE, [KEY_HOME] = SDL_SCANCODE_HOME, [KEY_END] = SDL_SCANCODE_END,
    [KEY_PAGEUP] = SDL_SCANCODE_PAGEUP, [KEY_PAGEDOWN] = SDL_SCANCODE_PAGEDOWN,
    [KEY_F2] = SDL_SCANCODE_F2, [KEY_F3] = SDL_SCANCODE_F3, [KEY_F4] = SDL_SCANCODE_F4, [KEY_F5] = SDL_SCANCODE_F5,
    [KEY_F6] = SDL_SCANCODE_F6, [KEY_F7] = SDL_SCANCODE_F7, [KEY_F9] = SDL_SCANCODE_F9, [KEY_F12] = SDL_SCANCODE_F12,
    [KEY_NUM_ADD] = SDL_SCANCODE_KP_PLUS, [KEY_NUM_SUB] = SDL_SCANCODE_KP_MINUS, [KEY_NUM_MUL] = SDL_SCANCODE_KP_MULTIPLY,
    [KEY_NUM_DIV] = SDL_SCANCODE_KP_DIVIDE, [KEY_NUM_DECIMAL] = SDL_SCANCODE_KP_PERIOD,
    [KEY_MINUS] = SDL_SCANCODE_MINUS, [KEY_EQUALS] = SDL_SCANCODE_EQUALS, [KEY_LBRACKET] = SDL_SCANCODE_LEFTBRACKET,
    [KEY_RBRACKET] = SDL_SCANCODE_RIGHTBRACKET, [KEY_SEMICOLON] = SDL_SCANCODE_SEMICOLON,
    [KEY_APOSTROPHE] = SDL_SCANCODE_APOSTROPHE, [KEY_COMMA] = SDL_SCANCODE_COMMA, [KEY_PERIOD] = SDL_SCANCODE_PERIOD,
    [KEY_SLASH] = SDL_SCANCODE_SLASH, [KEY_BACKSLASH] = SDL_SCANCODE_BACKSLASH, [KEY_GRAVE] = SDL_SCANCODE_GRAVE,
};

static SDL_Scancode code_of(int key) {
    if (key >= KEY_A && key <= KEY_Z) return SDL_SCANCODE_A + (SDL_Scancode)(key - KEY_A);
    if (key >= KEY_1 && key <= KEY_9) return SDL_SCANCODE_1 + (SDL_Scancode)(key - KEY_1);
    if (key >= KEY_NUM1 && key <= KEY_NUM9) return SDL_SCANCODE_KP_1 + (SDL_Scancode)(key - KEY_NUM1);
    return codes[key];
}

static int key_of(SDL_Scancode code) {
    for (int key = KEY_NONE + 1; key < KEY_COUNT && code != SDL_SCANCODE_UNKNOWN; key++)
        if (code_of(key) == code) return key;
    return KEY_NONE;
}

static int key_of_button(int button) {
    switch (button) {
    case SDL_BUTTON_LEFT: return KEY_MOUSE_L;
    case SDL_BUTTON_RIGHT: return KEY_MOUSE_R;
    case SDL_BUTTON_MIDDLE: return KEY_MOUSE_M;
    case SDL_BUTTON_X1: return KEY_MOUSE_X1;
    case SDL_BUTTON_X2: return KEY_MOUSE_X2;
    default: return KEY_NONE;
    }
}

int ikb_foreground(void) { return in_front; }
int ikb_down(int key) { return key > KEY_NONE && key < KEY_COUNT && down[key]; }
int ikb_escape(void) { return escape_down; }
int input_flight_key(void) { return in_front && f8_down; }

uint32_t input_key_char(int key) {
    if (key < KEY_MINUS || key > KEY_GRAVE) return 0;
    SDL_Keycode code = SDL_GetKeyFromScancode(code_of(key), SDL_KMOD_NONE, false);
    return code & SDLK_SCANCODE_MASK ? 0 : code;   // with the mask it is a key without a character
}

// ---- asking the window's thread ----

static uint32_t wake;                            // an event of our own, only there to wake it
static volatile int32_t place_wanted;            // the pointer is to go to
static volatile uint64_t wanted_place;           // here
static void wake_window(void) {
    if (!wake) return;
    SDL_Event e = {.type = wake};
    SDL_PushEvent(&e);
}

void ikb_cursor_update(void) { wake_window(); }   // every event looks at it again

void input_cursor_suspend(int on) {
    plat_xchg32(&pushed_aside, on != 0);
    wake_window();
}

// ---- the pointer ----

// Its place as two fractions of the window in one word, so that a reader never gets half of an old and half of a new one.
static volatile uint64_t place;
static volatile int32_t over_window;
static uint64_t place_pack(double x, double y) {
    x = x > 0 ? SDL_min(x, 1) : 0, y = y > 0 ? SDL_min(y, 1) : 0;   // no number at all counts as 0
    return (uint64_t)(uint32_t)(x * UINT32_MAX) << 32 | (uint32_t)(y * UINT32_MAX);
}
static float place_x(uint64_t p) { return (float)((double)(p >> 32) / UINT32_MAX); }
static float place_y(uint64_t p) { return (float)((double)(uint32_t)p / UINT32_MAX); }

int ikb_pointer(float *nx, float *ny) {
    if (!in_front || !__atomic_load_n(&over_window, __ATOMIC_ACQUIRE)) return 0;
    uint64_t p = __atomic_load_n(&place, __ATOMIC_ACQUIRE);
    *nx = place_x(p);
    *ny = place_y(p);
    return 1;
}

void ikb_pointer_set(float nx, float ny) {
    if (!(nx >= 0 && nx <= 1 && ny >= 0 && ny <= 1)) return;
    __atomic_store_n(&wanted_place, place_pack(nx, ny), __ATOMIC_RELEASE);
    plat_xchg32(&place_wanted, 1);
    wake_window();
}

// Window's thread, everything below. The pointer was seen at x, y (window units).
static void pointer_seen(float x, float y) {
    int w, h;
    if (!window || !SDL_GetWindowSize(window, &w, &h) || w < 1 || h < 1) return;
    __atomic_store_n(&place, place_pack(x / w, y / h), __ATOMIC_RELEASE);
    __atomic_store_n(&over_window, 1, __ATOMIC_RELEASE);
}

static void pointer_gone(void) { __atomic_store_n(&over_window, 0, __ATOMIC_RELEASE); }

// Where a system will not move the pointer (some Wayland desktops), the game's menus still use the wanted place until
// the player moves it.
static void pointer_place(void) {
    int w, h;
    if (!plat_xchg32(&place_wanted, 0) || !window || !in_front || !SDL_GetWindowSize(window, &w, &h)) return;
    uint64_t p = __atomic_load_n(&wanted_place, __ATOMIC_ACQUIRE);
    float x = place_x(p) * (float)w, y = place_y(p) * (float)h;
    SDL_WarpMouseInWindow(window, x, y);
    pointer_seen(x, y);
}

// The port's own pointer (pointer_image), or the usual arrow; looked at again whenever a setting changed.
static void pointer_picture(void) {
    static SDL_Cursor *own;
    static int own_shown, tried;
    static unsigned seen;
    if (!window || seen == cfg_version() + 1) return;
    seen = cfg_version() + 1;
    int want = cfg_bool("TOTK_POINTER_IMAGE");
    if (want && !tried) {
        tried = 1;
        float scale = SDL_GetWindowDisplayScale(window);
        int size = cursor_art_size(scale > 0 ? scale : 1), hot = 0;
        SDL_Surface *picture = SDL_CreateSurface(size, size, SDL_PIXELFORMAT_ARGB8888);
        if (picture && picture->pitch == 4 * size) {
            cursor_art(picture->pixels, size, &hot);
            own = SDL_CreateColorCursor(picture, hot, hot);
        }
        SDL_DestroySurface(picture);
        if (!own) rt_log("input: the pointer's image failed (%s); the arrow stays", SDL_GetError());
    }
    want = want && own;
    if (want != own_shown) SDL_SetCursor(want ? own : SDL_GetDefaultCursor());
    own_shown = want;
}

// ---- holding the mouse ----

static void hold_or_free(void) {
    if (!window) return;
    int hold = in_front && !pushed_aside && !mouse_wished_free() && input_cursor_allowed() &&
               !(SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED);
    if (hold == ikb_captured()) return;
    if (SDL_SetWindowRelativeMouseMode(window, hold)) mouse_is_held(hold);
    else rt_log("input: relative mouse mode %s failed (%s)", hold ? "on" : "off", SDL_GetError());
}

static void bring_up_to_date(void) {
    hold_or_free();
    pointer_place();   // after it: a menu that opens lets go first, and then the pointer goes to its middle
}

void input_sdl_window(SDL_Window *w) {
    window = w;
    wake = SDL_RegisterEvents(1);
    plat_xchg32(&in_front, (SDL_GetWindowFlags(w) & SDL_WINDOW_INPUT_FOCUS) != 0);
    pointer_gone();   // until it moves or comes in
    pointer_picture();
    hold_or_free();
}

void input_sdl_idle(void) {
    pointer_picture();
    bring_up_to_date();
}

// ---- events ----

static void on_key(const SDL_KeyboardEvent *e) {
    int key = key_of(e->scancode), first = e->down && !e->repeat;
    if (key != KEY_NONE) down[key] = e->down;
    if (e->scancode == SDL_SCANCODE_F8) plat_xchg32(&f8_down, e->down);
    if (e->scancode == SDL_SCANCODE_ESCAPE) {
        plat_xchg32(&escape_down, e->down);
        if (first && !coop_chat_typing()) mouse_wish_escape();   // there it only leaves the line
    }
    if (first && key != KEY_NONE && key == input_cursor_key() && !menu_is_open()) mouse_wish_key();
}

static void on_button(const SDL_MouseButtonEvent *e) {
    int key = key_of_button(e->button);
    if (key != KEY_NONE) down[key] = e->down;
    if (!ikb_captured()) pointer_seen(e->x, e->y);
    if (!e->down) return;
    if (mouse_wished_free()) mouse_wish_inside();   // input.c keeps this click from the game
    else if (key != KEY_NONE && key == input_cursor_key() && !menu_is_open()) mouse_wish_key();
}

static void on_wheel(const SDL_MouseWheelEvent *e) {
    float away = e->direction == SDL_MOUSEWHEEL_FLIPPED ? -e->y : e->y;
    // Over the picture it counts without being held too: the game's menus use it with the pointer.
    if (ikb_captured() || (in_front && over_window)) mouse_wheeled(away * 120.0);
    if (input_gameplay_active()) gameplay_tweaks_wheel(-away, ikb_down(KEY_C), ikb_down(KEY_MOUSE_R));
}

void input_sdl_event(const SDL_Event *e) {
    switch (e->type) {
    case SDL_EVENT_KEY_DOWN: case SDL_EVENT_KEY_UP:
        on_key(&e->key);
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN: case SDL_EVENT_MOUSE_BUTTON_UP:
        on_button(&e->button);
        break;
    case SDL_EVENT_MOUSE_WHEEL:
        on_wheel(&e->wheel);
        break;
    case SDL_EVENT_MOUSE_MOTION:
        mouse_moved(e->motion.xrel, e->motion.yrel);
        if (!ikb_captured()) pointer_seen(e->motion.x, e->motion.y);   // while held, x and y mean nothing
        break;
    case SDL_EVENT_WINDOW_MOUSE_ENTER: {
        float x, y;
        SDL_GetMouseState(&x, &y);
        pointer_seen(x, y);
        break;
    }
    case SDL_EVENT_WINDOW_MOUSE_LEAVE:
        pointer_gone();
        break;
    case SDL_EVENT_WINDOW_FOCUS_GAINED:
        plat_xchg32(&in_front, 1);
        break;
    case SDL_EVENT_WINDOW_FOCUS_LOST:   // another window hears of the keys let go from here on
        plat_xchg32(&in_front, 0);
        memset((void *)down, 0, sizeof down);
        plat_xchg32(&escape_down, 0);
        plat_xchg32(&f8_down, 0);
        pointer_gone();
        mouse_wish_inside();   // for the way back
        break;
    }
    bring_up_to_date();
}
