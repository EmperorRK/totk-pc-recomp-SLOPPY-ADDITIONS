// Keyboard and mouse of the Windows window (input_wsys.h). Keys and buttons are asked for when somebody wants to know;
// movement and the wheel come as raw input, before Windows applies its pointer speed; the window's messages say when to
// hold the mouse and when to let go.
#include <windows.h>
#include <stddef.h>
#include <stdint.h>

#include "cfg.h"
#include "coop_chat.h"
#include "gameplay_tweaks.h"
#include "host.h"
#include "input.h"
#include "input_map.h"
#include "input_win.h"
#include "input_wsys.h"
#include "ui/menu.h"

// ---- keys ----

// Windows' code of each key, apart from the letters and digits, which are their own characters.
static const uint8_t codes[KEY_COUNT] = {
    [KEY_SPACE] = VK_SPACE, [KEY_TAB] = VK_TAB, [KEY_ENTER] = VK_RETURN, [KEY_BACKSPACE] = VK_BACK,
    [KEY_LSHIFT] = VK_LSHIFT, [KEY_RSHIFT] = VK_RSHIFT, [KEY_LCTRL] = VK_LCONTROL, [KEY_RCTRL] = VK_RCONTROL,
    [KEY_LALT] = VK_LMENU, [KEY_CAPSLOCK] = VK_CAPITAL,
    [KEY_UP] = VK_UP, [KEY_DOWN] = VK_DOWN, [KEY_LEFT] = VK_LEFT, [KEY_RIGHT] = VK_RIGHT,
    [KEY_INSERT] = VK_INSERT, [KEY_DELETE] = VK_DELETE, [KEY_HOME] = VK_HOME, [KEY_END] = VK_END,
    [KEY_PAGEUP] = VK_PRIOR, [KEY_PAGEDOWN] = VK_NEXT,
    [KEY_MOUSE_L] = VK_LBUTTON, [KEY_MOUSE_R] = VK_RBUTTON, [KEY_MOUSE_M] = VK_MBUTTON,
    [KEY_MOUSE_X1] = VK_XBUTTON1, [KEY_MOUSE_X2] = VK_XBUTTON2,
    [KEY_F2] = VK_F2, [KEY_F3] = VK_F3, [KEY_F4] = VK_F4, [KEY_F5] = VK_F5, [KEY_F6] = VK_F6, [KEY_F7] = VK_F7,
    [KEY_F9] = VK_F9, [KEY_F12] = VK_F12,
    [KEY_NUM_ADD] = VK_ADD, [KEY_NUM_SUB] = VK_SUBTRACT, [KEY_NUM_MUL] = VK_MULTIPLY, [KEY_NUM_DIV] = VK_DIVIDE,
    [KEY_NUM_DECIMAL] = VK_DECIMAL,
    // Windows names these by what a US keyboard has there.
    [KEY_MINUS] = VK_OEM_MINUS, [KEY_EQUALS] = VK_OEM_PLUS, [KEY_COMMA] = VK_OEM_COMMA, [KEY_PERIOD] = VK_OEM_PERIOD,
    [KEY_SEMICOLON] = VK_OEM_1, [KEY_SLASH] = VK_OEM_2, [KEY_GRAVE] = VK_OEM_3, [KEY_LBRACKET] = VK_OEM_4,
    [KEY_BACKSLASH] = VK_OEM_5, [KEY_RBRACKET] = VK_OEM_6, [KEY_APOSTROPHE] = VK_OEM_7,
};

static int code_of(int key) {
    if (key >= KEY_A && key <= KEY_Z) return 'A' + key - KEY_A;
    if (key >= KEY_0 && key <= KEY_9) return '0' + key - KEY_0;
    if (key >= KEY_NUM0 && key <= KEY_NUM9) return VK_NUMPAD0 + key - KEY_NUM0;
    return key > KEY_NONE && key < KEY_COUNT ? codes[key] : 0;
}

static int code_down(int code) { return code && GetAsyncKeyState(code) < 0; }

int ikb_down(int key) { return code_down(code_of(key)); }
int ikb_escape(void) { return code_down(VK_ESCAPE); }

int ikb_foreground(void) {
    HWND window = gfx_window_handle();
    return window && GetForegroundWindow() == window;
}

int input_flight_key(void) { return ikb_foreground() && code_down(VK_F8); }

uint32_t input_key_char(int key) {
    if (key < KEY_MINUS || key > KEY_GRAVE) return 0;
    return MapVirtualKeyW((UINT)code_of(key), MAPVK_VK_TO_CHAR) & 0x7fffffff;   // without the mark of an accent key
}

// The code a key message is about. Shift, Control and Alt come as one code for both sides; the key's place on the
// keyboard tells which it is.
static int message_code(WPARAM w, LPARAM l) {
    if (w != VK_SHIFT && w != VK_CONTROL && w != VK_MENU) return (int)w;
    UINT place = (l >> 16 & 0xff) | (l & 1 << 24 ? 0xe000 : 0);
    return (int)MapVirtualKeyW(place, MAPVK_VSC_TO_VK_EX);
}

static int is_cursor_key(int code) { return code && code == code_of(input_cursor_key()) && !menu_is_open(); }

// ---- holding the mouse ----

static volatile LONG program_active, pushed_aside;   // WM_ACTIVATEAPP; the window is being moved, sized or switched
static SRWLOCK hold_lock = SRWLOCK_INIT;

// Holds the mouse if everything speaks for it, else lets it go. Any thread. Done again while it is held already:
// Windows forgets the limits when another window comes forward, and the window may have moved.
static void hold_or_free(HWND window) {
    AcquireSRWLockExclusive(&hold_lock);
    RECT area;
    int hold = window && program_active && !pushed_aside && !mouse_wished_free() && input_cursor_allowed() &&
               GetForegroundWindow() == window && !IsIconic(window) && GetClientRect(window, &area);
    if (hold) {
        POINT corner = {0, 0};
        hold = ClientToScreen(window, &corner) && OffsetRect(&area, corner.x, corner.y) && ClipCursor(&area);
    }
    if (!hold && ikb_captured()) ClipCursor(NULL);
    mouse_is_held(hold);
    ReleaseSRWLockExclusive(&hold_lock);
}

void ikb_cursor_update(void) { hold_or_free(gfx_window_handle()); }

void input_cursor_suspend(int on) {
    InterlockedExchange(&pushed_aside, on != 0);
    ikb_cursor_update();
}

// The pointer over the window's picture, in its pixels. 0 when it is elsewhere.
static int pointer_in(HWND window, RECT *area, POINT *at) {
    return window && GetForegroundWindow() == window && GetClientRect(window, area) && GetCursorPos(at) &&
           ScreenToClient(window, at) && PtInRect(area, *at);
}

int ikb_pointer(float *nx, float *ny) {
    RECT area;
    POINT at;
    if (!pointer_in(gfx_window_handle(), &area, &at)) return 0;
    *nx = (float)at.x / (float)area.right;
    *ny = (float)at.y / (float)area.bottom;
    return 1;
}

void ikb_pointer_set(float nx, float ny) {
    HWND window = gfx_window_handle();
    RECT area;
    if (!ikb_foreground() || !GetClientRect(window, &area)) return;
    POINT at = {(LONG)(nx * (float)area.right), (LONG)(ny * (float)area.bottom)};
    if (ClientToScreen(window, &at)) SetCursorPos(at.x, at.y);
}

// ---- the port's own pointer (pointer_image) ----

static HCURSOR pointer_make(int size) {
    BITMAPV5HEADER kind = {.bV5Size = sizeof kind, .bV5Width = size, .bV5Height = -size /* top row first */, .bV5Planes = 1,
                           .bV5BitCount = 32, .bV5Compression = BI_BITFIELDS, .bV5AlphaMask = 0xff000000, .bV5RedMask = 0xff0000,
                           .bV5GreenMask = 0xff00, .bV5BlueMask = 0xff};
    void *pixels = NULL;
    int hot = 0;
    HDC screen = GetDC(NULL);
    ICONINFO icon = {.fIcon = FALSE, .hbmColor = CreateDIBSection(screen, (BITMAPINFO *)&kind, DIB_RGB_COLORS, &pixels, NULL, 0),
                     .hbmMask = CreateBitmap(size, size, 1, 1, NULL)};   // Windows wants one, and goes by the alpha
    ReleaseDC(NULL, screen);
    HCURSOR made = NULL;
    if (icon.hbmColor && icon.hbmMask) {
        cursor_art(pixels, size, &hot);
        icon.xHotspot = icon.yHotspot = (DWORD)hot;
        made = CreateIconIndirect(&icon);
    }
    if (icon.hbmColor) DeleteObject(icon.hbmColor);
    if (icon.hbmMask) DeleteObject(icon.hbmMask);
    return made;
}

// For the screen the window is on; NULL when Windows would not make it. One that was made for another screen is not
// destroyed, as it may be on screen right now.
static HCURSOR pointer_for(HWND window) {
    static HCURSOR pointer;
    static int pointer_size;
    UINT dots = GetDpiForWindow(window);
    int size = cursor_art_size(dots ? dots / 96.0 : 1);
    if (size != pointer_size) {
        HCURSOR made = pointer_make(size);
        if (made) pointer = made, pointer_size = size;
    }
    return pointer;
}

// ---- the window's messages ----

static void on_raw_input(HRAWINPUT handle) {
    RAWINPUT in;
    UINT room = sizeof in, got = GetRawInputData(handle, RID_INPUT, &in, &room, sizeof in.header);
    if (got == (UINT)-1 || got < offsetof(RAWINPUT, data.mouse) + sizeof in.data.mouse || in.header.dwType != RIM_TYPEMOUSE) return;
    const RAWMOUSE *mouse = &in.data.mouse;
    if (!(mouse->usFlags & MOUSE_MOVE_ABSOLUTE)) mouse_moved(mouse->lLastX, mouse->lLastY);
    // Over the picture the wheel counts without being held too: the game's menus use it with the pointer.
    float x, y;
    if (mouse->usButtonFlags & RI_MOUSE_WHEEL && (ikb_captured() || ikb_pointer(&x, &y)))
        mouse_wheeled((SHORT)mouse->usButtonData);
}

int input_window_msg(HWND window, UINT message, WPARAM w, LPARAM l, LRESULT *res) {
    switch (message) {
    case WM_CREATE: {
        const RAWINPUTDEVICE mice = {.usUsagePage = 1, .usUsage = 2, .hwndTarget = window};
        if (!RegisterRawInputDevices(&mice, 1, sizeof mice)) rt_log("input: raw mouse registration failed (%lu)", GetLastError());
        break;
    }
    case WM_INPUT:   // Windows itself still has to see it, to free it
        on_raw_input((HRAWINPUT)l);
        break;
    case WM_MOUSEWHEEL:
        if (input_gameplay_active())
            gameplay_tweaks_wheel(-(double)GET_WHEEL_DELTA_WPARAM(w) / WHEEL_DELTA, ikb_down(KEY_C), ikb_down(KEY_MOUSE_R));
        break;

    case WM_KEYDOWN: case WM_SYSKEYDOWN: {   // the second is Alt
        if (l & 1 << 30) break;              // held on: only the first counts
        if (w == VK_ESCAPE) {
            if (coop_chat_typing()) break;   // it only leaves the line
            mouse_wish_escape();
            hold_or_free(window);
        } else if (is_cursor_key(message_code(w, l))) {
            mouse_wish_key();
            hold_or_free(window);
            *res = 0;
            return 1;                        // it does nothing else
        }
        break;
    }
    case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_MBUTTONDOWN: case WM_XBUTTONDOWN: {
        int code = message == WM_LBUTTONDOWN ? VK_LBUTTON : message == WM_RBUTTONDOWN ? VK_RBUTTON :
                   message == WM_MBUTTONDOWN ? VK_MBUTTON : GET_XBUTTON_WPARAM(w) == XBUTTON1 ? VK_XBUTTON1 : VK_XBUTTON2;
        if (mouse_wished_free()) mouse_wish_inside();   // input.c keeps this click from the game
        else if (is_cursor_key(code)) mouse_wish_key();
        else break;
        hold_or_free(window);
        break;
    }
    case WM_MOUSEACTIVATE:   // comes before WM_ACTIVATEAPP, so that a click on the frame does not take hold first
        if (LOWORD(l) != HTCLIENT) mouse_wish_outside();
        break;

    case WM_ACTIVATEAPP:
        if (!w) mouse_wish_inside();   // for the way back
        InterlockedExchange(&program_active, w != 0);
        hold_or_free(window);
        break;
    case WM_CLOSE:
        InterlockedExchange(&program_active, 0);
        hold_or_free(window);
        break;
    case WM_SETFOCUS: case WM_KILLFOCUS: case WM_SIZE: case WM_MOVE:
        hold_or_free(window);
        break;
    case WM_ENTERSIZEMOVE: case WM_EXITSIZEMOVE:
        input_cursor_suspend(message == WM_ENTERSIZEMOVE);
        break;

    case WM_SETCURSOR: {
        if (LOWORD(l) != HTCLIENT) break;
        HCURSOR pointer = ikb_captured() || !cfg_bool("TOTK_POINTER_IMAGE") ? NULL : pointer_for(window);
        if (!pointer && !ikb_captured()) break;   // the usual arrow
        SetCursor(pointer);
        *res = TRUE;
        return 1;
    }
    case WM_SYSCOMMAND:   // Alt alone opens the window's menu, in which the whole game would stand still
        if ((w & 0xfff0) == SC_KEYMENU && l == 0) {
            *res = 0;
            return 1;
        }
        break;
    }
    return 0;
}
